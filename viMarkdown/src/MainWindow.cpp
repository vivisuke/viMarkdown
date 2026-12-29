#include "MainWindow.h"
#include "LangDialog.h"
#include "MarkdownPreview.h"
#include "MarkdownPreviewQ.h"
#include "MindMapView.h"
#include "SlideShow.h"
#include "TextEdit.h"
#include "UserAuthDialog.h"
#include <QApplication>
#include <QBuffer>
#include <QCalendarWidget>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QIcon>
#include <QInputMethod>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMarginsF>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPixmap>
#include <QPrintDialog>
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>
#include <QPrinter>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QStyle>
#include <QStyleHints>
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
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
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
#include "diff.h"
#include "GapBufferTest.h"
#include "LineMgrTest.h"
#include "ViewLineMgrTest.h"
#include "TextDocumentTest.h"
#include "ViTest.h"

namespace {
const int N_RECENT_FILES = 10 + 26;

QIcon makeIgnoreCaseIcon(bool dark)
{
    const QColor fg = dark ? QColor(0xF0, 0xF0, 0xF0) : QColor(0x20, 0x20, 0x20);
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    QFont f = QApplication::font();
    f.setPixelSize(24);
    p.setFont(f);
    p.setPen(fg);
    p.drawText(pm.rect(), Qt::AlignCenter, QStringLiteral("Aa"));
    p.setPen(QPen(fg, 2.5));
    p.drawLine(8, 8, 40, 40);
    return QIcon(pm);
}

QIcon makeRegExpIcon(bool dark)
{
    const QColor fg = dark ? QColor(0xF0, 0xF0, 0xF0) : QColor(0x20, 0x20, 0x20);
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    QFont f = QApplication::font();
    f.setPixelSize(18);
    p.setFont(f);
    p.setPen(fg);
    p.drawText(QRect(0, 3, 48, 22), Qt::AlignCenter, QStringLiteral("reg"));
    p.drawText(QRect(0, 22, 48, 22), Qt::AlignCenter, QStringLiteral("exp"));
    return QIcon(pm);
}

QPixmap tintPixmap(const QPixmap &src, const QColor &color)
{
    if (src.isNull())
        return src;
    QPixmap tinted(src.size());
    tinted.setDevicePixelRatio(src.devicePixelRatio());
    tinted.fill(Qt::transparent);
    QPainter p(&tinted);
    p.drawPixmap(0, 0, src);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(tinted.rect(), color);
    return tinted;
}

QIcon tintIconForDarkMode(const QIcon &src)
{
    if (src.isNull())
        return src;
    QList<QSize> sizes = src.availableSizes();
    if (sizes.isEmpty())
        sizes.append(QSize(48, 48));
    QIcon out;
    const QColor normalFg(0xF0, 0xF0, 0xF0);
    const QColor disabledFg(0x70, 0x70, 0x70);
    for (const QSize &sz : sizes) {
        const QPixmap base = src.pixmap(sz);
        if (base.isNull())
            continue;
        const QPixmap normalPm = tintPixmap(base, normalFg);
        const QPixmap disabledPm = tintPixmap(base, disabledFg);
        out.addPixmap(normalPm, QIcon::Normal, QIcon::Off);
        out.addPixmap(normalPm, QIcon::Normal, QIcon::On);
        out.addPixmap(normalPm, QIcon::Active, QIcon::Off);
        out.addPixmap(normalPm, QIcon::Active, QIcon::On);
        out.addPixmap(normalPm, QIcon::Selected, QIcon::Off);
        out.addPixmap(normalPm, QIcon::Selected, QIcon::On);
        out.addPixmap(disabledPm, QIcon::Disabled, QIcon::Off);
        out.addPixmap(disabledPm, QIcon::Disabled, QIcon::On);
    }
    return out;
}
const QStringView KEY_RECENT_FILES(u"recentFilePaths");
const QStringView KEY_RECENT_DIFF_FILES(u"recentDiffFilePaths");
const QStringView KEY_FAVORITE_FILES(u"favoriteFilePaths");
const QStringView KEY_LINE_SPACING_PERCENT(u"editor/lineSpacingPercent");
const QStringView KEY_HEADING_COLOR(u"editor/headingColor");
const QStringView KEY_EMPHASIS_COLOR(u"editor/emphasisColor");
const QStringView KEY_SEARCH_MATCH_COLOR(u"editor/searchMatchColor");
const QStringView KEY_CONTROL_MARK_COLOR(u"editor/controlMarkColor");
const QStringView KEY_LINENUM_BG_COLOR(u"editor/lineNumBgColor");
const QStringView KEY_SAVED_LINE_COLOR(u"editor/savedLineColor");
const QStringView KEY_MODIFIED_LINE_COLOR(u"editor/modifiedLineColor");
const QStringView KEY_EDITOR_FONT_FAMILY(u"editor/fontFamily");
const QStringView KEY_EDITOR_FONT_SIZE(u"editor/fontSize");
const QStringView KEY_PREVIEW_FONT_FAMILY(u"preview/fontFamily");
const QStringView KEY_PREVIEW_FONT_SIZE(u"preview/fontSize");
const QStringView KEY_PREVIEW_LINE_SPACING_PERCENT(u"preview/lineSpacingPercent");
const QStringView KEY_PRINT_FONT_SIZE(u"print/fontSize");
const QStringView KEY_OUTPUT_FONT_FAMILY(u"output/fontFamily");
const QStringView KEY_OUTPUT_FONT_SIZE(u"output/fontSize");
const QStringView KEY_TABLE_HEADER_COLOR(u"preview/tableHeaderColor");
const QStringView KEY_TABLE_ZEBRA_COLOR1(u"preview/tableZebraColor1");
const QStringView KEY_TABLE_ZEBRA_COLOR2(u"preview/tableZebraColor2");
const QStringView KEY_CODE_BLOCK_BG_COLOR(u"preview/codeBlockBgColor");
const QStringView KEY_QUOTE_BG_COLOR(u"preview/quoteBgColor");
const QStringView KEY_DARK_HEADING_COLOR(u"editor/dark/headingColor");
const QStringView KEY_DARK_EMPHASIS_COLOR(u"editor/dark/emphasisColor");
const QStringView KEY_DARK_SEARCH_MATCH_COLOR(u"editor/dark/searchMatchColor");
const QStringView KEY_DARK_CONTROL_MARK_COLOR(u"editor/dark/controlMarkColor");
const QStringView KEY_DARK_LINENUM_BG_COLOR(u"editor/dark/lineNumBgColor");
const QStringView KEY_DARK_SAVED_LINE_COLOR(u"editor/dark/savedLineColor");
const QStringView KEY_DARK_MODIFIED_LINE_COLOR(u"editor/dark/modifiedLineColor");
const QStringView KEY_DARK_TABLE_HEADER_COLOR(u"preview/dark/tableHeaderColor");
const QStringView KEY_DARK_TABLE_ZEBRA_COLOR1(u"preview/dark/tableZebraColor1");
const QStringView KEY_DARK_TABLE_ZEBRA_COLOR2(u"preview/dark/tableZebraColor2");
const QStringView KEY_DARK_CODE_BLOCK_BG_COLOR(u"preview/dark/codeBlockBgColor");
const QStringView KEY_DARK_QUOTE_BG_COLOR(u"preview/dark/quoteBgColor");
const QStringView KEY_VI_KEYBIND(u"editor/viKeybind");
const QStringView KEY_AUTO_SVG_CMPL(u"editor/autoSvgCompleter");
const QStringView KEY_PRINT_MARGIN_LEFT(u"print/marginLeftMm");
const QStringView KEY_PRINT_MARGIN_RIGHT(u"print/marginRightMm");
const QStringView KEY_PAGE_LAYOUT_MODE(u"preview/pageLayoutMode");
const QStringView KEY_PRINT_MARGIN_TOP(u"print/marginTopMm");
const QStringView KEY_PRINT_MARGIN_BOTTOM(u"print/marginBottomMm");
const QStringView KEY_PRINT_PAGE_SIZE(u"print/pageSize");
const QStringView KEY_PRINT_LANDSCAPE(u"print/landscape");
const QStringView KEY_PRINT_COLUMNS(u"print/columns");
const QStringView KEY_PRINT_JUSTIFY_BODY(u"print/justifyBody");
const QStringView KEY_PRINT_JA_EN_SPACING_DIV(u"print/jaEnSpacingDiv");
const QStringView KEY_PRINT_HANGING_PUNCT(u"print/hangingPunctuation");
const QStringView KEY_PRINT_LINE_END_HALF_WIDTH(u"print/lineEndHalfWidth");
const QStringView KEY_PRINT_KNUTH_PLASS(u"print/knuthPlass");
const QStringView KEY_PRINT_HF_SHOW_HEADER(u"print/hf/showHeader");
const QStringView KEY_PRINT_HF_HEADER_LINE(u"print/hf/headerLine");
const QStringView KEY_PRINT_HF_HEADER_LEFT(u"print/hf/headerLeft");
const QStringView KEY_PRINT_HF_HEADER_CENTER(u"print/hf/headerCenter");
const QStringView KEY_PRINT_HF_HEADER_RIGHT(u"print/hf/headerRight");
const QStringView KEY_PRINT_HF_SHOW_FOOTER(u"print/hf/showFooter");
const QStringView KEY_PRINT_HF_FOOTER_LINE(u"print/hf/footerLine");
const QStringView KEY_PRINT_HF_FOOTER_LEFT(u"print/hf/footerLeft");
const QStringView KEY_PRINT_HF_FOOTER_CENTER(u"print/hf/footerCenter");
const QStringView KEY_PRINT_HF_FOOTER_RIGHT(u"print/hf/footerRight");
const QStringView KEY_PRINT_HF_SKIP_FIRST(u"print/hf/skipFirstPage");
const QStringView KEY_HEADING_H1_CENTER(u"preview/heading/h1Center");
const QStringView KEY_HEADING_H1_SCALE(u"preview/heading/h1ScalePct");
const QStringView KEY_HEADING_H1_TOP(u"preview/heading/h1TopMarginPx");
const QStringView KEY_HEADING_H1_BOTTOM(u"preview/heading/h1BottomMarginPx");

MarkdownPreview::HeadingStyle loadHeadingStyle(const QSettings &settings)
{
    MarkdownPreview::HeadingStyle hs = MarkdownPreview::HeadingStyle::defaults();
    hs.h1Center = settings.value(KEY_HEADING_H1_CENTER, hs.h1Center).toBool();
    hs.h1ScalePct = qBound(50, settings.value(KEY_HEADING_H1_SCALE, hs.h1ScalePct).toInt(), 400);
    hs.h1TopMarginPx = qBound(0, settings.value(KEY_HEADING_H1_TOP, hs.h1TopMarginPx).toInt(), 100);
    hs.h1BottomMarginPx = qBound(0, settings.value(KEY_HEADING_H1_BOTTOM, hs.h1BottomMarginPx).toInt(), 100);
    for (int r = 0; r < 5; ++r) {
        const QString prefix = QStringLiteral("preview/heading/h%1/").arg(r + 2);
        auto &lv = hs.levels[r];
        lv.scalePct = qBound(50, settings.value(prefix + QStringLiteral("scalePct"), lv.scalePct).toInt(), 400);
        lv.barWidthPx = qBound(0, settings.value(prefix + QStringLiteral("barWidthPx"), lv.barWidthPx).toInt(), 40);
        const QColor lc = settings.value(prefix + QStringLiteral("lightBarColor")).value<QColor>();
        if (lc.isValid()) lv.lightBarColor = lc;
        const QColor dc = settings.value(prefix + QStringLiteral("darkBarColor")).value<QColor>();
        if (dc.isValid()) lv.darkBarColor = dc;
        lv.topMarginPx = qBound(0, settings.value(prefix + QStringLiteral("topMarginPx"), lv.topMarginPx).toInt(), 100);
        lv.bottomMarginPx = qBound(0, settings.value(prefix + QStringLiteral("bottomMarginPx"), lv.bottomMarginPx).toInt(), 100);
        lv.separator = settings.value(prefix + QStringLiteral("separator"), lv.separator).toBool();
    }
    return hs;
}

void saveHeadingStyle(QSettings &settings, const MarkdownPreview::HeadingStyle &hs)
{
    settings.setValue(KEY_HEADING_H1_CENTER, hs.h1Center);
    settings.setValue(KEY_HEADING_H1_SCALE, hs.h1ScalePct);
    settings.setValue(KEY_HEADING_H1_TOP, hs.h1TopMarginPx);
    settings.setValue(KEY_HEADING_H1_BOTTOM, hs.h1BottomMarginPx);
    for (int r = 0; r < 5; ++r) {
        const QString prefix = QStringLiteral("preview/heading/h%1/").arg(r + 2);
        const auto &lv = hs.levels[r];
        settings.setValue(prefix + QStringLiteral("scalePct"), lv.scalePct);
        settings.setValue(prefix + QStringLiteral("barWidthPx"), lv.barWidthPx);
        settings.setValue(prefix + QStringLiteral("lightBarColor"), lv.lightBarColor);
        settings.setValue(prefix + QStringLiteral("darkBarColor"), lv.darkBarColor);
        settings.setValue(prefix + QStringLiteral("topMarginPx"), lv.topMarginPx);
        settings.setValue(prefix + QStringLiteral("bottomMarginPx"), lv.bottomMarginPx);
        settings.setValue(prefix + QStringLiteral("separator"), lv.separator);
    }
}
const QStringView KEY_SEARCH_HISTORY(u"search/history");
const QStringView KEY_REPLACE_HISTORY(u"search/replace");
const QStringView KEY_SEARCH_IGNORE_CASE(u"search/ignoreCase");
const QStringView KEY_SEARCH_REGEXP(u"search/regexp");
const QStringView KEY_GREP_DIR_HISTORY(u"search/grepDir");
const QStringView KEY_GREP_SUBDIR(u"search/grepSubdir");
const QStringView KEY_GREP_CLEAR_OUTPUT(u"search/grepClearOutput");
const QStringView KEY_GREP_FILTER(u"search/grepFilter");
const QStringView KEY_DIRBAR_FILTER(u"dirBar/filter");
const QStringView KEY_CLIPBOARD_HISTORY(u"edit/clipboardHistory");
const QStringView KEY_WINDOW_GEOMETRY(u"window/geometry");
const QStringView KEY_WINDOW_STATE(u"window/state");
const QStringView KEY_SETTINGS_LAST_TAB(u"settings/lastTab");
const QStringView KEY_USE_RICHTEXTEDIT_PREVIEW(u"preview/useRichTextEdit");
const QStringView KEY_USER_TYPE(u"userType");
const QStringView KEY_AUTH_PASSWORD(u"authPassword");
const QStringView KEY_AUTH_PASSWORD_LEN(u"authPasswordLen");
const char PROP_BASE_TITLE[] = "baseTitle";
const char PROP_ENCODING[] = "encoding";
const char PROP_WITH_BOM[] = "withBOM";
const char PROP_USE_CRLF[] = "useCRLF";
const char PROP_FILE_MTIME[] = "fileMtime";
const char PROP_FILE_SIZE[] = "fileSize";
const char PROP_SYNCING_SCROLL[] = "syncingScroll";

struct ScrollSyncGuard {
    QWidget *tab = nullptr;
    bool prev = false;
    explicit ScrollSyncGuard(QWidget *w) : tab(w) {
        if (tab) {
            prev = tab->property(PROP_SYNCING_SCROLL).toBool();
            tab->setProperty(PROP_SYNCING_SCROLL, true);
        }
    }
    ~ScrollSyncGuard() {
        if (tab)
            tab->setProperty(PROP_SYNCING_SCROLL, prev);
    }
};
}

namespace {
bool detectPreferEucJpOverSjis(QByteArrayView data, int &outEucErrors, int &outSjisErrors)
{
    const qsizetype sampleLen = qMin<qsizetype>(data.size(), 65536);
    int sjisScore = 0, sjisErr = 0;
    int eucScore = 0, eucErr = 0;

    for (qsizetype i = 0; i < sampleLen; ) {
        const uchar b1 = static_cast<uchar>(data[i]);
        if (b1 < 0x80) {
            ++i;
            continue;
        }
        if (b1 >= 0xA1 && b1 <= 0xDF) {
            sjisScore += 1;
            ++i;
            continue;
        }
        if (((b1 >= 0x81 && b1 <= 0x9F) || (b1 >= 0xE0 && b1 <= 0xFC)) && i + 1 < sampleLen) {
            const uchar b2 = static_cast<uchar>(data[i + 1]);
            if ((b2 >= 0x40 && b2 <= 0x7E) || (b2 >= 0x80 && b2 <= 0xFC)) {
                if (b1 >= 0x81 && b1 <= 0x83) sjisScore += 4;
                else if (b1 >= 0x88 && b1 <= 0x9F) sjisScore += 3;
                else if (b1 >= 0xE0 && b1 <= 0xEA) sjisScore += 2;
                else sjisScore += 1;
                i += 2;
                continue;
            }
        }
        ++sjisErr;
        ++i;
    }

    for (qsizetype i = 0; i < sampleLen; ) {
        const uchar b1 = static_cast<uchar>(data[i]);
        if (b1 < 0x80) {
            ++i;
            continue;
        }
        if (b1 >= 0xA1 && b1 <= 0xFE && i + 1 < sampleLen) {
            const uchar b2 = static_cast<uchar>(data[i + 1]);
            if (b2 >= 0xA1 && b2 <= 0xFE) {
                if (b1 == 0xA1 || b1 == 0xA2 || b1 == 0xA4 || b1 == 0xA5) eucScore += 4;
                else if (b1 >= 0xB0 && b1 <= 0xCF) eucScore += 3;
                else if (b1 >= 0xD0 && b1 <= 0xF4) eucScore += 2;
                else eucScore += 1;
                i += 2;
                continue;
            }
        } else if (b1 == 0x8E && i + 1 < sampleLen) {
            const uchar b2 = static_cast<uchar>(data[i + 1]);
            if (b2 >= 0xA1 && b2 <= 0xDF) {
                eucScore += 2;
                i += 2;
                continue;
            }
        } else if (b1 == 0x8F && i + 2 < sampleLen) {
            const uchar b2 = static_cast<uchar>(data[i + 1]);
            const uchar b3 = static_cast<uchar>(data[i + 2]);
            if (b2 >= 0xA1 && b2 <= 0xFE && b3 >= 0xA1 && b3 <= 0xFE) {
                eucScore += 2;
                i += 3;
                continue;
            }
        }
        ++eucErr;
        ++i;
    }

    outEucErrors = eucErr;
    outSjisErrors = sjisErr;
    if (eucErr == 0 && sjisErr > 0) return true;
    if (sjisErr == 0 && eucErr > 0) return false;
    if (eucErr != sjisErr) return eucErr < sjisErr;
    return eucScore > sjisScore;
}

#ifdef Q_OS_WIN
QString decodeEucJpWin(QByteArrayView bytes)
{
    if (bytes.isEmpty())
        return QString();
    const int srcLen = static_cast<int>(bytes.size());
    const int wlen = MultiByteToWideChar(20932, 0, bytes.data(), srcLen, nullptr, 0);
    if (wlen <= 0)
        return QString();
    QString out(wlen, Qt::Uninitialized);
    MultiByteToWideChar(20932, 0, bytes.data(), srcLen, reinterpret_cast<LPWSTR>(out.data()), wlen);
    return out;
}

QByteArray encodeEucJpWin(const QString &text, bool &outOk)
{
    outOk = true;
    if (text.isEmpty())
        return QByteArray();
    const int srcLen = static_cast<int>(text.size());
    const int blen = WideCharToMultiByte(20932, 0, reinterpret_cast<LPCWCH>(text.utf16()), srcLen, nullptr, 0, nullptr, nullptr);
    if (blen <= 0) {
        outOk = false;
        return QByteArray();
    }
    QByteArray out(blen, Qt::Uninitialized);
    WideCharToMultiByte(20932, 0, reinterpret_cast<LPCWCH>(text.utf16()), srcLen, out.data(), blen, nullptr, nullptr);
    return out;
}
#endif
}

bool readTextFileWithMeta(const QString &filePath, QString &content,
                          int &encoding, bool &withBOM,
                          bool &useCRLF, QString &errorMsg,
                          bool *outDecodeError)
{
    if (outDecodeError)
        *outDecodeError = false;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        errorMsg = file.errorString();
        return false;
    }
    const QByteArray raw = file.readAll();
    file.close();

    withBOM = false;
    QStringConverter::Encoding qtEnc = QStringConverter::Utf8;
    encoding = static_cast<int>(qtEnc);
    qsizetype dataStart = 0;

    if (raw.size() >= 3 && raw.startsWith("\xEF\xBB\xBF")) {
        withBOM = true;
        qtEnc = QStringConverter::Utf8;
        dataStart = 3;
    } else if (raw.size() >= 2 && raw.startsWith("\xFF\xFE")) {
        withBOM = true;
        qtEnc = QStringConverter::Utf16LE;
        dataStart = 2;
    } else if (raw.size() >= 2 && raw.startsWith("\xFE\xFF")) {
        withBOM = true;
        qtEnc = QStringConverter::Utf16BE;
        dataStart = 2;
    } else if (raw.size() >= 2 && (raw.size() % 2) == 0) {
        //	BOM なし UTF-16LE / UTF-16BE の自動判定：
        //	NUL バイトが奇数番目に偏っていれば UTF-16LE、偶数番目に偏っていれば UTF-16BE
        const qsizetype sampleLen = qMin<qsizetype>(raw.size(), 4096);
        int evenNul = 0, oddNul = 0;
        for (qsizetype i = 0; i + 1 < sampleLen; i += 2) {
            if (raw[i] == '\0') ++evenNul;
            if (raw[i + 1] == '\0') ++oddNul;
        }
        if (oddNul > 0 && evenNul == 0)
            qtEnc = QStringConverter::Utf16LE;
        else if (evenNul > 0 && oddNul == 0)
            qtEnc = QStringConverter::Utf16BE;
        else if (oddNul >= 4 && oddNul > evenNul * 4)
            qtEnc = QStringConverter::Utf16LE;
        else if (evenNul >= 4 && evenNul > oddNul * 4)
            qtEnc = QStringConverter::Utf16BE;
    }

    encoding = static_cast<int>(qtEnc);
    const QByteArrayView payload = QByteArrayView(raw).sliced(dataStart);
    QStringDecoder decoder(qtEnc);
    QString decoded = decoder.decode(payload);
    bool decodeErr = decoder.hasError();
    if (!withBOM && qtEnc == QStringConverter::Utf8 && decodeErr) {
        int eucErr = 0, sjisErr = 0;
        const bool preferEuc = detectPreferEucJpOverSjis(payload, eucErr, sjisErr);
#ifdef Q_OS_WIN
        if (preferEuc) {
            const QString eucDecoded = decodeEucJpWin(payload);
            if (!eucDecoded.isEmpty() || payload.isEmpty()) {
                encoding = kEncodingEucJp;
                decoded = eucDecoded;
                decodeErr = (eucErr > 0);
            }
        }
#else
        Q_UNUSED(preferEuc);
#endif
        if (encoding != kEncodingEucJp) {
            encoding = static_cast<int>(QStringConverter::System);
            QStringDecoder sysDec(QStringConverter::System);
            decoded = sysDec.decode(payload);
            decodeErr = sysDec.hasError();
        }
    }
    if (outDecodeError)
        *outDecodeError = decodeErr;
    content = decoded;
    useCRLF = content.contains(QStringLiteral("\r\n"));
    content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    content.replace(QChar('\r'), QChar('\n'));
    return true;
}

namespace {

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
        setDateTextFormat(QDate(), QTextCharFormat());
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
        QColor bg;
        if (di.totalTodo > 0) {
            if (di.openTodo == 0) {
                bg = QColor(0xC8, 0xF2, 0xC8);	//	全ToDo完了（淡いグリーン）
            } else {
                bg = QColor(0xFF, 0xD6, 0xE0);	//	未完ToDo有り（淡いピンク）
            }
        } else {
            bg = QColor(0xC8, 0xD8, 0xF8);		//	Notesのみ（淡い青）
        }
        painter->fillRect(rect, bg);

        const bool isSelected = (date == selectedDate());
        const bool inShownMonth = (date.year() == yearShown() && date.month() == monthShown());
        QColor fg(0x18, 0x18, 0x18);
        if (date.dayOfWeek() == Qt::Sunday)
            fg = QColor(0xC0, 0x20, 0x20);
        else if (date.dayOfWeek() == Qt::Saturday)
            fg = QColor(0x20, 0x40, 0xB8);
        if (!inShownMonth)
            fg.setAlpha(128);

        if (isSelected) {
            QFont f = painter->font();
            f.setBold(true);
            painter->setFont(f);
            QPen selPen(palette().color(QPalette::Highlight), 2);
            painter->setPen(selPen);
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(rect.adjusted(1, 1, -1, -1));
        }

        painter->setPen(fg);
        painter->drawText(rect, Qt::AlignCenter, QString::number(date.day()));
        painter->restore();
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
        connect(this, &QTabBar::tabMoved, this, [this](int from, int to) {
            if (m_dragTabIndex == from)
                m_dragTabIndex = to;
        });
    }

    void setTabDraggedOutCallback(std::function<void(int, const QPoint &)> cb)
    {
        m_onTabDraggedOut = std::move(cb);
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
        if ((event->buttons() & Qt::LeftButton) && m_dragTabIndex >= 0 && m_pressedCloseTab < 0) {
            const QRect tabBarZone = rect().adjusted(-20, -28, 20, 28);
            const bool outside = !tabBarZone.contains(pos);
            if (outside != m_draggingOut) {
                m_draggingOut = outside;
                if (m_draggingOut)
                    setCursor(Qt::DragMoveCursor);
                else
                    unsetCursor();
            }
        }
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
                m_dragTabIndex = -1;
                m_draggingOut = false;
                event->accept();
                return;
            }
            m_dragTabIndex = tab;
            m_draggingOut = false;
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
        const bool wasDraggingOut = (event->button() == Qt::LeftButton) && m_draggingOut && (m_dragTabIndex >= 0);
        const int draggedIdx = m_dragTabIndex;
        const QPoint dropGlobalPos = event->globalPosition().toPoint();
        m_dragTabIndex = -1;
        m_draggingOut = false;
        if (wasDraggingOut)
            unsetCursor();
        QTabBar::mouseReleaseEvent(event);
        if (wasDraggingOut && m_onTabDraggedOut) {
            auto cb = m_onTabDraggedOut;
            QTimer::singleShot(0, this, [cb, draggedIdx, dropGlobalPos]() {
                cb(draggedIdx, dropGlobalPos);
            });
        }
    }

private:
    int m_hoveredTab = -1;
    bool m_hoveredClose = false;
    int m_pressedCloseTab = -1;
    int m_dragTabIndex = -1;
    bool m_draggingOut = false;
    std::function<void(int, const QPoint &)> m_onTabDraggedOut;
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

class FullScreenMindMapWindow : public QWidget
{
public:
    explicit FullScreenMindMapWindow(bool dark, QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_DeleteOnClose, true);
        setFocusPolicy(Qt::StrongFocus);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        m_view = new MindMapView(this);
        layout->addWidget(m_view, 1);

        auto *footer = new QWidget(this);
        footer->setStyleSheet(dark
            ? QStringLiteral("QWidget { background-color: #1F1F23; border-top: 1px solid #3A3A40; } QLabel { color: #B0B0B8; font-size: 12px; border: none; }")
            : QStringLiteral("QWidget { background-color: #F4F5F7; border-top: 1px solid #D8DCE3; } QLabel { color: #555A64; font-size: 12px; border: none; }"));
        auto *footerLayout = new QHBoxLayout(footer);
        footerLayout->setContentsMargins(12, 4, 12, 4);
        footerLayout->setSpacing(12);

        m_statusLabel = new QLabel(footer);
        m_hintLabel = new QLabel(
            QStringLiteral("F2: Edit   Space: Fold   Ctrl+Wheel: Zoom   Ctrl+S: Save   Esc / Alt+F12: Exit"),
            footer);
        footerLayout->addWidget(m_statusLabel, 1);
        footerLayout->addWidget(m_hintLabel, 0, Qt::AlignRight);
        layout->addWidget(footer);

        auto *exitShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_F12), this);
        exitShortcut->setContext(Qt::WindowShortcut);
        QObject::connect(exitShortcut, &QShortcut::activated, this, &QWidget::close);

        auto *saveShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_S), this);
        saveShortcut->setContext(Qt::WindowShortcut);
        QObject::connect(saveShortcut, &QShortcut::activated, this, [this]() {
            if (m_onSave)
                m_onSave();
        });
    }

    MindMapView *mindMapView() const { return m_view; }
    void setSaveCallback(std::function<void()> cb) { m_onSave = std::move(cb); }
    void setStatusMessage(const QString &msg)
    {
        if (m_statusLabel)
            m_statusLabel->setText(msg);
    }

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape) {
            event->accept();
            close();
            return;
        }
        QWidget::keyPressEvent(event);
    }

private:
    MindMapView *m_view = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_hintLabel = nullptr;
    std::function<void()> m_onSave;
};
}

MainWindow::ThemeColors MainWindow::ThemeColors::defaultLight()
{
    ThemeColors c;
    c.heading      = QColor(0x80, 0x00, 0x00);
    c.emphasis     = QColor(0x00, 0x33, 0xAA);
    c.searchMatch  = QColor(0xFF, 0xF5, 0x9D);
    c.controlMark  = QColor(0x8A, 0xB7, 0xE5);
    c.lineNumBg    = QColor(0xDC, 0xDC, 0xDC);
    c.savedLine    = QColor(0xC0, 0xE0, 0xC0);
    c.modifiedLine = QColor(0xFF, 0xFF, 0xFF);
    c.tableHeader  = QColor(0xE6, 0xF0, 0xFF);
    c.tableZebra1  = QColor(0xFF, 0xFF, 0xFF);
    c.tableZebra2  = QColor(0xFF, 0xFF, 0xE0);
    c.codeBlockBg  = QColor(0xF8, 0xF8, 0xF8);
    c.quoteBg      = QColor(0xF0, 0xF8, 0xFF);
    return c;
}

MainWindow::ThemeColors MainWindow::ThemeColors::defaultDark()
{
    ThemeColors c;
    c.heading      = QColor(0xFF, 0x8A, 0x80);
    c.emphasis     = QColor(0x82, 0xB1, 0xFF);
    c.searchMatch  = QColor(0x66, 0x55, 0x00);
    c.controlMark  = QColor(0x64, 0xA0, 0xDC);
    c.lineNumBg    = QColor(0x2D, 0x2D, 0x30);
    c.savedLine    = QColor(0x2E, 0x4A, 0x36);
    c.modifiedLine = QColor(0x4A, 0x4A, 0x52);
    c.tableHeader  = QColor(0x2C, 0x3E, 0x50);
    c.tableZebra1  = QColor(0x1E, 0x1E, 0x1E);
    c.tableZebra2  = QColor(0x2A, 0x2A, 0x2E);
    c.codeBlockBg  = QColor(0x28, 0x2C, 0x34);
    c.quoteBg      = QColor(0x1E, 0x2A, 0x38);
    return c;
}

bool MainWindow::isSystemDarkMode()
{
    if (const QStyleHints *hints = QGuiApplication::styleHints())
        return hints->colorScheme() == Qt::ColorScheme::Dark;
    return false;
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindowClass())
    , m_lightColors(ThemeColors::defaultLight())
    , m_darkColors(ThemeColors::defaultDark())
{
    ui->setupUi(this);
    setFocusPolicy(Qt::StrongFocus);
    ui->plainTextEdit->setFocusPolicy(Qt::ClickFocus);
    ui->plainTextEdit->viewport()->installEventFilter(this);
    {
        QSettings settings;
        auto loadColor = [&](QStringView key, QColor &dst) {
            QColor c = settings.value(key, dst).value<QColor>();
            if (c.isValid()) dst = c;
        };
        int pct = settings.value(KEY_LINE_SPACING_PERCENT, 0).toInt();
        pct = qBound(0, (pct / 10) * 10, 100);
        m_lineSpacingPercent = pct;
        loadColor(KEY_HEADING_COLOR, m_lightColors.heading);
        loadColor(KEY_EMPHASIS_COLOR, m_lightColors.emphasis);
        loadColor(KEY_SEARCH_MATCH_COLOR, m_lightColors.searchMatch);
        loadColor(KEY_CONTROL_MARK_COLOR, m_lightColors.controlMark);
        loadColor(KEY_LINENUM_BG_COLOR, m_lightColors.lineNumBg);
        loadColor(KEY_SAVED_LINE_COLOR, m_lightColors.savedLine);
        loadColor(KEY_MODIFIED_LINE_COLOR, m_lightColors.modifiedLine);
        loadColor(KEY_TABLE_HEADER_COLOR, m_lightColors.tableHeader);
        loadColor(KEY_TABLE_ZEBRA_COLOR1, m_lightColors.tableZebra1);
        loadColor(KEY_TABLE_ZEBRA_COLOR2, m_lightColors.tableZebra2);
        loadColor(KEY_CODE_BLOCK_BG_COLOR, m_lightColors.codeBlockBg);
        loadColor(KEY_QUOTE_BG_COLOR, m_lightColors.quoteBg);

        loadColor(KEY_DARK_HEADING_COLOR, m_darkColors.heading);
        loadColor(KEY_DARK_EMPHASIS_COLOR, m_darkColors.emphasis);
        loadColor(KEY_DARK_SEARCH_MATCH_COLOR, m_darkColors.searchMatch);
        loadColor(KEY_DARK_CONTROL_MARK_COLOR, m_darkColors.controlMark);
        loadColor(KEY_DARK_LINENUM_BG_COLOR, m_darkColors.lineNumBg);
        loadColor(KEY_DARK_SAVED_LINE_COLOR, m_darkColors.savedLine);
        loadColor(KEY_DARK_MODIFIED_LINE_COLOR, m_darkColors.modifiedLine);
        loadColor(KEY_DARK_TABLE_HEADER_COLOR, m_darkColors.tableHeader);
        loadColor(KEY_DARK_TABLE_ZEBRA_COLOR1, m_darkColors.tableZebra1);
        loadColor(KEY_DARK_TABLE_ZEBRA_COLOR2, m_darkColors.tableZebra2);
        loadColor(KEY_DARK_CODE_BLOCK_BG_COLOR, m_darkColors.codeBlockBg);
        loadColor(KEY_DARK_QUOTE_BG_COLOR, m_darkColors.quoteBg);

        m_editorFontFamily = settings.value(KEY_EDITOR_FONT_FAMILY).toString();
        m_editorFontSize = qBound(3, settings.value(KEY_EDITOR_FONT_SIZE, 10).toInt(), 64);
        m_previewFontFamily = settings.value(KEY_PREVIEW_FONT_FAMILY).toString();
        m_previewFontSize = qBound(3, settings.value(KEY_PREVIEW_FONT_SIZE, 10).toInt(), 64);
        int previewPct = settings.value(KEY_PREVIEW_LINE_SPACING_PERCENT, 0).toInt();
        m_previewLineSpacingPercent = qBound(0, (previewPct / 10) * 10, 100);
        m_outputFontFamily = settings.value(KEY_OUTPUT_FONT_FAMILY, QStringLiteral("Courier New")).toString();
        if (m_outputFontFamily.trimmed().isEmpty())
            m_outputFontFamily = QStringLiteral("Courier New");
        m_outputFontSize = qBound(3, settings.value(KEY_OUTPUT_FONT_SIZE, 10).toInt(), 64);
        m_viKeybind = settings.value(KEY_VI_KEYBIND, false).toBool();
        m_autoSvgCompleter = settings.value(KEY_AUTO_SVG_CMPL, true).toBool();
        m_printMarginLeftMm = qBound(0, settings.value(KEY_PRINT_MARGIN_LEFT, 10).toInt(), 100);
        m_printMarginRightMm = qBound(0, settings.value(KEY_PRINT_MARGIN_RIGHT, 10).toInt(), 100);
        m_printMarginTopMm = qBound(0, settings.value(KEY_PRINT_MARGIN_TOP, 10).toInt(), 100);
        m_printMarginBottomMm = qBound(0, settings.value(KEY_PRINT_MARGIN_BOTTOM, 10).toInt(), 100);
        m_printPageSizeId = settings.value(KEY_PRINT_PAGE_SIZE, -1).toInt();
        m_printLandscape = settings.value(KEY_PRINT_LANDSCAPE, false).toBool();
        m_printColumns = qBound(1, settings.value(KEY_PRINT_COLUMNS, 1).toInt(), 4);
        m_justifyBody = settings.value(KEY_PRINT_JUSTIFY_BODY, true).toBool();
        {
            const int rawDiv = settings.value(KEY_PRINT_JA_EN_SPACING_DIV, 4).toInt();
            m_jaEnSpacingDiv = (rawDiv <= 0) ? 0 : qBound(2, rawDiv, 4);
        }
        m_hangingPunctuation = settings.value(KEY_PRINT_HANGING_PUNCT, true).toBool();
        m_lineEndHalfWidth = settings.value(KEY_PRINT_LINE_END_HALF_WIDTH, true).toBool();
        m_knuthPlassEnabled = settings.value(KEY_PRINT_KNUTH_PLASS, true).toBool();
        m_printHF.showHeader = settings.value(KEY_PRINT_HF_SHOW_HEADER, m_printHF.showHeader).toBool();
        m_printHF.headerLine = settings.value(KEY_PRINT_HF_HEADER_LINE, m_printHF.headerLine).toBool();
        m_printHF.headerLeft = settings.value(KEY_PRINT_HF_HEADER_LEFT, m_printHF.headerLeft).toString();
        m_printHF.headerCenter = settings.value(KEY_PRINT_HF_HEADER_CENTER, m_printHF.headerCenter).toString();
        m_printHF.headerRight = settings.value(KEY_PRINT_HF_HEADER_RIGHT, m_printHF.headerRight).toString();
        m_printHF.showFooter = settings.value(KEY_PRINT_HF_SHOW_FOOTER, m_printHF.showFooter).toBool();
        m_printHF.footerLine = settings.value(KEY_PRINT_HF_FOOTER_LINE, m_printHF.footerLine).toBool();
        m_printHF.footerLeft = settings.value(KEY_PRINT_HF_FOOTER_LEFT, m_printHF.footerLeft).toString();
        m_printHF.footerCenter = settings.value(KEY_PRINT_HF_FOOTER_CENTER, m_printHF.footerCenter).toString();
        m_printHF.footerRight = settings.value(KEY_PRINT_HF_FOOTER_RIGHT, m_printHF.footerRight).toString();
        m_printHF.skipFirstPage = settings.value(KEY_PRINT_HF_SKIP_FIRST, m_printHF.skipFirstPage).toBool();
        m_headingStyle = loadHeadingStyle(settings);
        m_pageLayoutMode = settings.value(KEY_PAGE_LAYOUT_MODE, false).toBool();
        m_useRichTextEditPreview = settings.value(KEY_USE_RICHTEXTEDIT_PREVIEW, true).toBool();
        m_searchIgnoreCase = settings.value(KEY_SEARCH_IGNORE_CASE, true).toBool();
        m_searchRegExp = settings.value(KEY_SEARCH_REGEXP, true).toBool();
        m_grepSubDir = settings.value(KEY_GREP_SUBDIR, false).toBool();
        m_grepClearOutput = settings.value(KEY_GREP_CLEAR_OUTPUT, true).toBool();
        m_grepFilter = settings.value(KEY_GREP_FILTER, QStringLiteral("*.md; *.markdown")).toString();
        if (m_grepFilter.trimmed().isEmpty())
            m_grepFilter = QStringLiteral("*.md; *.markdown");
        m_toolbarSearchHist = settings.value(KEY_SEARCH_HISTORY).toStringList();
        while (m_toolbarSearchHist.size() > 20)
            m_toolbarSearchHist.pop_back();
        m_replaceHist = settings.value(KEY_REPLACE_HISTORY).toStringList();
        while (m_replaceHist.size() > 20)
            m_replaceHist.pop_back();
        m_grepDirHist = settings.value(KEY_GREP_DIR_HISTORY).toStringList();
        while (m_grepDirHist.size() > 20)
            m_grepDirHist.pop_back();
        m_clipboardHist = settings.value(KEY_CLIPBOARD_HISTORY).toStringList();
        while (m_clipboardHist.size() > 50)
            m_clipboardHist.pop_back();
    }
    if (QClipboard *cb = QApplication::clipboard()) {
        connect(cb, &QClipboard::dataChanged, this, &MainWindow::onClipboardDataChanged);
        onClipboardDataChanged();
    }
    ui->action_ViKeybind->setChecked(m_viKeybind);
    applyOutputFont(m_outputFontFamily, m_outputFontSize);
    m_tabWidget = new HoverCloseTabWidget(this);
    m_fileWatcher = new QFileSystemWatcher(this);
    connect(m_fileWatcher, &QFileSystemWatcher::fileChanged, this, &MainWindow::onWatchedFileChanged);
    if (QStyleHints *hints = QGuiApplication::styleHints()) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this]() {
            applyActiveThemeColors();
            applyThemeIcons();
        });
    }
    m_tabWidget->setTabsClosable(false);
    m_tabWidget->setMovable(true);
    m_tabWidget->setDocumentMode(true);
    setCentralWidget(m_tabWidget);
    connect(m_tabWidget, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
    connect(m_tabWidget->tabBar(), &QTabBar::tabCloseRequested, this, &MainWindow::onTabCloseRequested);
    if (auto *htb = dynamic_cast<HoverCloseTabBar *>(m_tabWidget->tabBar())) {
        htb->setTabDraggedOutCallback([this](int idx, const QPoint &globalPos) {
            onTabDraggedOut(idx, globalPos);
        });
    }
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
    dirBrowseBtn->setToolTip(tr("Select Directory"));
    dirBrowseBtn->setFocusPolicy(Qt::ClickFocus);
    connect(dirBrowseBtn, &QPushButton::clicked, this, [this]() {
        const QString chosen = QFileDialog::getExistingDirectory(this, tr("Select Directory"), m_currentDirBarPath);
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
        QStringLiteral("*.md; *.markdown"),
        QStringLiteral("*.txt"),
        QStringLiteral("*.*")
    });
    {
        QSettings settings;
        const QString savedFilter = settings.value(KEY_DIRBAR_FILTER, QStringLiteral("*.md; *.markdown")).toString().trimmed();
        m_dirFilterCB->setCurrentText(savedFilter.isEmpty() ? QStringLiteral("*.md; *.markdown") : savedFilter);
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

    QAction *outlineAct = m_outlineDock->toggleViewAction();
    outlineAct->setText(tr("&OutlineBar"));
    QAction *dirAct = m_dirDock->toggleViewAction();
    dirAct->setText(tr("&DirectoryBar"));
    QAction *outputAct = ui->outputBar->toggleViewAction();
    outputAct->setText(tr("Outpu&tBar"));
    QAction *calAct = m_calendarDock->toggleViewAction();
    calAct->setText(tr("&CalendarBar"));
    ui->menuView->insertAction(ui->action_ClearOutput, outlineAct);
    ui->menuView->insertAction(ui->action_ClearOutput, dirAct);
    ui->menuView->insertAction(ui->action_ClearOutput, outputAct);
    {
        const QList<QAction *> viewActs = ui->menuView->actions();
        const int clearIdx = viewActs.indexOf(ui->action_ClearOutput);
        QAction *beforeCal = (clearIdx >= 0 && clearIdx + 1 < viewActs.size()) ? viewActs[clearIdx + 1] : ui->action_SlideShow;
        ui->menuView->insertAction(beforeCal, calAct);
    }
    connect(ui->action_ClearOutput, &QAction::triggered, this, [this]() {
        if (ui && ui->plainTextEdit)
            ui->plainTextEdit->clear();
    });
    connect(ui->action_SlideShow, &QAction::triggered, this, [this]() { onSlideShow(false); });
    connect(ui->action_SlideShowCur, &QAction::triggered, this, [this]() { onSlideShow(true); });
    m_actPageLayoutMode = ui->action_PageLayoutMode;
    m_actPageLayoutMode->setChecked(m_pageLayoutMode);
    connect(m_actPageLayoutMode, &QAction::toggled, this, [this](bool checked) {
        m_pageLayoutMode = checked;
        QSettings settings;
        settings.setValue(KEY_PAGE_LAYOUT_MODE, m_pageLayoutMode);
        if (m_tabWidget) {
            for (int i = 0; i < m_tabWidget->count(); ++i) {
                if (auto *sp = qobject_cast<QSplitter *>(m_tabWidget->widget(i))) {
                    auto *ed = dynamic_cast<TextEdit *>(sp->widget(0));
                    if (auto *pv = dynamic_cast<MarkdownPreviewQ *>(sp->widget(1))) {
                        pv->setPageLayoutMode(m_pageLayoutMode);
                        if (ed && ed->markdownHighlight() && !ed->isDiffMode())
                            pv->setMarkdown(ed->document());
                    }
                    if (sp->count() >= 6) {
                        if (auto *proto = dynamic_cast<MarkdownPreview *>(sp->widget(5)))
                            proto->setPageLayoutMode(m_pageLayoutMode);
                    }
                }
            }
        }
    });
    m_actMindMapMode = ui->action_MindMapMode;
    connect(m_actMindMapMode, &QAction::toggled, this, &MainWindow::onToggleMindMapMode);
    connect(ui->action_FullScreenMindMapMode, &QAction::triggered, this, &MainWindow::onFullScreenMindMapMode);

    ui->menuView->addSeparator();
    auto *actZoomIn = ui->menuView->addAction(tr("Zoom &In"));
    actZoomIn->setShortcuts({
        QKeySequence(Qt::CTRL | Qt::Key_Plus),
        QKeySequence(Qt::CTRL | Qt::Key_Equal),
    });
    auto *actZoomOut = ui->menuView->addAction(tr("Zoom &Out"));
    actZoomOut->setShortcuts({
        QKeySequence(Qt::CTRL | Qt::Key_Minus),
    });
    auto *actResetZoom = ui->menuView->addAction(tr("Reset &Zoom"));
    actResetZoom->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    auto applyActiveZoom = [this](int dir) {
        QWidget *fw = QApplication::focusWidget();
        bool onPreview = false;
        MindMapView *onMindMap = nullptr;
        for (QWidget *w = fw; w; w = w->parentWidget()) {
            if (auto *mm = dynamic_cast<MindMapView *>(w)) {
                onMindMap = mm;
                break;
            }
            if (dynamic_cast<MarkdownPreview *>(w) || dynamic_cast<MarkdownPreviewQ *>(w)) {
                onPreview = true;
                break;
            }
        }
        if (onMindMap) {
            onMindMap->zoomStep(dir);
            statusBar()->showMessage(tr("MindMap Zoom: %1%").arg(onMindMap->zoomPercent()), 5000);
        } else if (onPreview) {
            const int newZoom = (dir == 0) ? 100 : qBound(10, m_previewZoomPercent + dir * 10, 300);
            if (newZoom != m_previewZoomPercent)
                applyPreviewZoom(newZoom);
            statusBar()->showMessage(tr("Preview Zoom: %1%").arg(m_previewZoomPercent), 5000);
        } else if (activeTextEdit()) {
            const int newSize = (dir == 0) ? 10 : qBound(3, m_editorFontSize + dir, 64);
            if (newSize != m_editorFontSize) {
                applyEditorFont(m_editorFontFamily, newSize);
                QSettings settings;
                settings.setValue(KEY_EDITOR_FONT_SIZE, m_editorFontSize);
            }
            statusBar()->showMessage(tr("Editor Font Size: %1 pt").arg(m_editorFontSize), 5000);
        }
    };
    connect(actZoomIn, &QAction::triggered, this, [applyActiveZoom]() { applyActiveZoom(+1); });
    connect(actZoomOut, &QAction::triggered, this, [applyActiveZoom]() { applyActiveZoom(-1); });
    connect(actResetZoom, &QAction::triggered, this, [applyActiveZoom]() { applyActiveZoom(0); });

    connect(ui->action_JumpBack, &QAction::triggered, this, &MainWindow::onJumpBack);
    connect(ui->action_JumpForward, &QAction::triggered, this, &MainWindow::onJumpForward);
    connect(ui->action_SwitchPane, &QAction::triggered, this, &MainWindow::onSwitchPane);
    ui->action_AltFile->setShortcuts({
        QKeySequence(Qt::CTRL | Qt::Key_AsciiCircum),
        QKeySequence(Qt::CTRL | Qt::Key_6),
    });
    connect(ui->action_AltFile, &QAction::triggered, this, &MainWindow::onSwitchToAltFile);

    m_actDiffMode = ui->action_DiffMode;
    connect(m_actDiffMode, &QAction::toggled, this, &MainWindow::onToggleDiffMode);
    connect(ui->action_DiffWithFile, &QAction::triggered, this, &MainWindow::onDiffWithFile);
    m_recentDiffMenu = ui->menu_RecentDiffFiles;
    connect(m_recentDiffMenu, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_RecentDiffFiles);
    connect(ui->action_DiffWithClipboard, &QAction::triggered, this, &MainWindow::onDiffWithClipboard);
    m_diffTimer = new QTimer(this);
    m_diffTimer->setSingleShot(true);
    m_diffTimer->setInterval(100);
    connect(m_diffTimer, &QTimer::timeout, this, [this]() {
        if (m_pendingDiffTab)
            recomputeDiffForTab(m_pendingDiffTab);
    });
    m_actKeisenMode = ui->action_KeisenMode;
    connect(m_actKeisenMode, &QAction::toggled, this, [this](bool checked) {
        applyKeisenState(checked, m_thickKeisen, true);
    });
    m_actThinKeisen = ui->action_ThinKeisen;
    m_actThickKeisen = ui->action_ThickKeisen;
    connect(m_actThinKeisen, &QAction::triggered, this, [this]() {
        const bool nextEnabled = !(m_keisenMode && !m_thickKeisen);
        applyKeisenState(nextEnabled, false, true);
    });
    connect(m_actThickKeisen, &QAction::triggered, this, [this]() {
        const bool nextEnabled = !(m_keisenMode && m_thickKeisen);
        applyKeisenState(nextEnabled, true, true);
    });
    connect(ui->action_OpenNextLineKeisen, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->openLineWithKeisen(true);
            edit->setFocus();
        }
    });
    connect(ui->action_OpenPrevLineKeisen, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->openLineWithKeisen(false);
            edit->setFocus();
        }
    });
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    //	メニューバーをメインツールバーに統合（viMarkdown と同じ方式）
    ui->mainToolBar->insertWidget(ui->action_Undo, ui->menuBar);
#endif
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
    m_actIgnoreCase = new QAction(makeIgnoreCaseIcon(isSystemDarkMode()), tr("Ignore Case"), this);
    m_actIgnoreCase->setCheckable(true);
    m_actIgnoreCase->setChecked(m_searchIgnoreCase);
    m_actIgnoreCase->setToolTip(tr("Ignore Case (Aa)"));
    m_actRegExp = new QAction(makeRegExpIcon(isSystemDarkMode()), tr("RegExp"), this);
    m_actRegExp->setCheckable(true);
    m_actRegExp->setChecked(m_searchRegExp);
    m_actRegExp->setToolTip(tr("Regular Expression"));

    //	Redo ボタンのすぐ右（AlignLeft の手前）に検索コンボ＋Aa＋regexp を配置
    ui->mainToolBar->insertWidget(ui->action_AlignLeft, m_searchCB);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, m_actIgnoreCase);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, m_actRegExp);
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
    connect(ui->action_Find, &QAction::triggered, this, [this]() {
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
    connect(ui->action_FindNext, &QAction::triggered, this, [this, runToolbarSearch]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        const QString pat = m_searchCB ? m_searchCB->currentText() : QString();
        if (!pat.isEmpty())
            runToolbarSearch(pat, true);
        else
            edit->viEngine()->searchNext(edit, true);
    });
    connect(ui->action_FindPrev, &QAction::triggered, this, [this, runToolbarSearch]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        const QString pat = m_searchCB ? m_searchCB->currentText() : QString();
        if (!pat.isEmpty())
            runToolbarSearch(pat, false);
        else
            edit->viEngine()->searchNext(edit, false);
    });
    connect(ui->action_FindWord, &QAction::triggered, this, [this, runToolbarSearch]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        QString word = edit->textCursor().hasSelection()
            ? edit->textCursor().selectedText()
            : edit->wordAtCursor();
        if (word.isEmpty() || word.contains(QChar('\n'))) return;
        const QString pat = m_searchRegExp ? QRegularExpression::escape(word) : word;
        runToolbarSearch(pat, true);
    });
    connect(ui->action_ClearSearchHL, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->clearSearchHighlight();
        if (m_searchCB) {
            QSignalBlocker sb(m_searchCB);
            m_searchCB->clearEditText();
        }
    });
    connect(ui->action_Replace, &QAction::triggered, this, &MainWindow::onReplace);
    connect(ui->action_Grep, &QAction::triggered, this, &MainWindow::onGrep);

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
    connect(ui->action_NewWindow, &QAction::triggered, this, &MainWindow::onNewWindow);
    connect(ui->action_NewTab, &QAction::triggered, this, &MainWindow::onNewTab);
    connect(ui->action_Open, &QAction::triggered, this, &MainWindow::onOpen);
    connect(ui->action_Save, &QAction::triggered, this, &MainWindow::onSave);
    connect(ui->action_SaveAs, &QAction::triggered, this, &MainWindow::onSaveAs);
    connect(ui->action_ExportPDF, &QAction::triggered, this, &MainWindow::onExportPDF);
    connect(ui->action_ExportHTML, &QAction::triggered, this, &MainWindow::onExportHTML);
    connect(ui->action_ExportODT, &QAction::triggered, this, &MainWindow::onExportODT);
    connect(ui->action_ExportTeX, &QAction::triggered, this, &MainWindow::onExportTeX);
    connect(ui->action_Print, &QAction::triggered, this, &MainWindow::onPrint);
    connect(ui->action_PrintPreview, &QAction::triggered, this, &MainWindow::onPrintPreview);
    connect(ui->action_Close, &QAction::triggered, this, &MainWindow::onClose);
    connect(ui->action_Exit, &QAction::triggered, this, &QWidget::close);
    connect(ui->action_Undo, &QAction::triggered, this, &MainWindow::onUndo);
    connect(ui->action_Redo, &QAction::triggered, this, &MainWindow::onRedo);
    auto focusedRichPreview = [](QWidget *fw) -> MarkdownPreview * {
        if (!fw) return nullptr;
        if (auto *rp = dynamic_cast<MarkdownPreview *>(fw)) return rp;
        return dynamic_cast<MarkdownPreview *>(fw->parentWidget());
    };
    connect(ui->action_Cut, &QAction::triggered, this, [this, focusedRichPreview]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->cut(); return; }
            if (auto *rp = focusedRichPreview(fw)) { rp->cutToSource(); return; }
            if (auto *prev = dynamic_cast<MarkdownPreviewQ *>(fw)) { prev->cutToSource(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->cut(); return; }
            if (qobject_cast<QPlainTextEdit *>(fw)) return;
        }
        if (TextEdit *edit = activeTextEdit())
            edit->cut();
    });
    connect(ui->action_Copy, &QAction::triggered, this, [this, focusedRichPreview]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->copy(); return; }
            if (auto *rp = focusedRichPreview(fw)) { rp->copy(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->copy(); return; }
            if (auto *pte = qobject_cast<QPlainTextEdit *>(fw)) { pte->copy(); return; }
        }
        if (TextEdit *edit = activeTextEdit())
            edit->copy();
    });
    connect(ui->action_Paste, &QAction::triggered, this, [this, focusedRichPreview]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->paste(); return; }
            if (auto *rp = focusedRichPreview(fw)) { rp->pasteToSource(); return; }
            if (auto *prev = dynamic_cast<MarkdownPreviewQ *>(fw)) { prev->pasteToSource(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->paste(); return; }
            if (qobject_cast<QPlainTextEdit *>(fw)) return;
        }
        if (TextEdit *edit = activeTextEdit())
            edit->paste();
    });
    connect(ui->action_ClipboardHist, &QAction::triggered, this, &MainWindow::onClipboardHistory);

    connect(ui->action_SelectAll, &QAction::triggered, this, [this, focusedRichPreview]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->selectAll(); return; }
            if (auto *rp = focusedRichPreview(fw)) { rp->selectAll(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->selectAll(); return; }
            if (auto *pte = qobject_cast<QPlainTextEdit *>(fw)) { pte->selectAll(); return; }
        }
        if (TextEdit *edit = activeTextEdit())
            edit->selectAll();
    });
    connect(ui->action_CsvToGfmTable, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            if (edit->convertCsvToGfmTable()) {
                edit->setFocus();
                statusBar()->showMessage(tr("Converted CSV to GFM Table"), 3000);
            } else {
                statusBar()->showMessage(tr("No CSV block or selection to convert"), 3000);
            }
        }
    });
    connect(ui->action_GfmToCsvTable, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            if (edit->convertGfmTableToCsv()) {
                edit->setFocus();
                statusBar()->showMessage(tr("Converted GFM Table to CSV"), 3000);
            } else {
                statusBar()->showMessage(tr("No GFM Table at cursor or selection"), 3000);
            }
        }
    });
    auto connectConvert = [this](QAction *act, TextEdit::TextConvertMode mode) {
        connect(act, &QAction::triggered, this, [this, mode]() {
            if (TextEdit *edit = activeTextEdit()) {
                edit->convertSelection(mode);
                edit->setFocus();
            }
        });
    };
    connectConvert(ui->action_LettersHalfToFull,  TextEdit::TextConvertMode::LettersHalfToFull);
    connectConvert(ui->action_LettersFullToHalf,  TextEdit::TextConvertMode::LettersFullToHalf);
    connectConvert(ui->action_AlnumHalfToFull,    TextEdit::TextConvertMode::AlnumHalfToFull);
    connectConvert(ui->action_AlnumFullToHalf,    TextEdit::TextConvertMode::AlnumFullToHalf);
    connectConvert(ui->action_DigitsHalfToFull,   TextEdit::TextConvertMode::DigitsHalfToFull);
    connectConvert(ui->action_DigitsFullToHalf,   TextEdit::TextConvertMode::DigitsFullToHalf);
    connectConvert(ui->action_KatakanaHalfToFull, TextEdit::TextConvertMode::KatakanaHalfToFull);
    connectConvert(ui->action_KatakanaFullToHalf, TextEdit::TextConvertMode::KatakanaFullToHalf);
    connectConvert(ui->action_SymbolsHalfToFull,  TextEdit::TextConvertMode::SymbolsHalfToFull);
    connectConvert(ui->action_SymbolsFullToHalf,  TextEdit::TextConvertMode::SymbolsFullToHalf);
    connectConvert(ui->action_KatakanaToHiragana, TextEdit::TextConvertMode::KatakanaToHiragana);
    connectConvert(ui->action_HiraganaToKatakana, TextEdit::TextConvertMode::HiraganaToKatakana);
    connect(ui->action_Heading, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleHeading();
            edit->setFocus();
        }
    });
    connect(ui->action_List, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleList();
            edit->setFocus();
        }
    });
    connect(ui->action_SeqNum, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleSeqNum();
            edit->setFocus();
        }
    });
    connect(ui->action_Checkbox, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleCheckbox();
            edit->setFocus();
        }
    });
    connect(ui->action_Bold, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleInline(QStringLiteral("**"));
            edit->setFocus();
        }
    });
    connect(ui->action_Italic, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleInline(QStringLiteral("*"));
            edit->setFocus();
        }
    });
    connect(ui->action_Strike, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleInline(QStringLiteral("~~"));
            edit->setFocus();
        }
    });
    connect(ui->action_Link, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->makeLink();
            edit->setFocus();
        }
    });
    connect(ui->action_Note, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->makeNote();
            edit->setFocus();
        }
    });
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_Heading);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_List);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_SeqNum);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_Checkbox);
    ui->mainToolBar->insertSeparator(ui->action_AlignLeft);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_Bold);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_Italic);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_Strike);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_Link);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, ui->action_Note);
    ui->mainToolBar->insertSeparator(ui->action_AlignLeft);

    connect(ui->action_AlignLeft, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit())
            edit->setLineAlignment(Qt::AlignLeft);
    });
    connect(ui->action_AlignCenter, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit())
            edit->setLineAlignment(Qt::AlignCenter);
    });
    connect(ui->action_AlignRight, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit())
            edit->setLineAlignment(Qt::AlignRight);
    });
    connect(ui->action_Indent, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit())
            edit->indent();
    });
    connect(ui->action_Unindent, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit())
            edit->unindent();
    });
    ui->action_ToggleCheckbox->setShortcuts({
        QKeySequence(Qt::CTRL | Qt::Key_Return),
        QKeySequence(Qt::CTRL | Qt::Key_Enter),
    });
    connect(ui->action_ToggleCheckbox, &QAction::triggered, this, [this]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        MindMapView *mindMap = currentMindMapView();
        QWidget *fw = QApplication::focusWidget();
        if (mindMap && fw && (fw == mindMap || mindMap->isAncestorOf(fw)))
            return;
        MarkdownPreview *richPreview = currentRichPreview();
        MarkdownPreviewQ *preview = currentPreviewEdit();
        if (richPreview && fw && (fw == richPreview || richPreview->isAncestorOf(fw))) {
            const int ln = edit->document()->lineMgr().lineAtPos(richPreview->currentSrcPos());
            edit->toggleCheckboxAtLine(ln);
        } else if (preview && fw && (fw == preview || preview->isAncestorOf(fw))) {
            const int srcPos = preview->prvToSrcPos(preview->textCursor().position());
            const int ln = edit->document()->lineMgr().lineAtPos(srcPos);
            edit->toggleCheckboxAtLine(ln);
        } else if (TextEdit *active = activeTextEdit()) {
            active->toggleCheckboxAtCursor();
        }
    });
    connect(ui->action_Complete, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->setFocus();
            edit->checkSvgCompleter(true);
        }
    });
    updateUndoRedoEnabled();
    connect(ui->action_Language, &QAction::triggered, this, &MainWindow::onAction_Language);
    connect(ui->action_Settings, &QAction::triggered, this, [this]() { onSettings(); });
    auto *fontColorSettingsSc = new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F8), this);
    connect(fontColorSettingsSc, &QShortcut::activated, this, [this]() { onSettings(1); });
    m_cmdLine = new QLineEdit(this);
    m_cmdLine->setFrame(false);
    m_cmdLine->hide();
    m_cmdLine->installEventFilter(this);
    statusBar()->addPermanentWidget(m_cmdLine, 1);
    setupEncodingCombo();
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
                if (auto *sp = qobject_cast<QSplitter *>(m_tabWidget->widget(i)); sp && sp->count() >= 5) {
                    if (auto *mm = dynamic_cast<MindMapView *>(sp->widget(4)))
                        mm->setViKeybind(m_viKeybind);
                }
            }
        }
        statusBar()->showMessage(m_viKeybind ? tr("vi keybind: ON (-- NORMAL --)") : tr("vi keybind: OFF"), 3000);
    });
    connect(ui->menu_RecentFiles, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_RecentFiles);
    {
        auto *recentFilesBtn = new QToolButton(ui->fileToolBar);
        recentFilesBtn->setArrowType(Qt::DownArrow);
        recentFilesBtn->setAutoRaise(true);
        recentFilesBtn->setFocusPolicy(Qt::ClickFocus);
        recentFilesBtn->setToolTip(tr("Recent Files"));
        auto syncRecentBtnSize = [recentFilesBtn](Qt::Orientation ori) {
            if (ori == Qt::Vertical) {
                recentFilesBtn->setMinimumSize(0, 14);
                recentFilesBtn->setMaximumSize(QWIDGETSIZE_MAX, 14);
                recentFilesBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            } else {
                recentFilesBtn->setMinimumSize(16, 0);
                recentFilesBtn->setMaximumSize(16, QWIDGETSIZE_MAX);
                recentFilesBtn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
            }
        };
        syncRecentBtnSize(ui->fileToolBar->orientation());
        connect(ui->fileToolBar, &QToolBar::orientationChanged, recentFilesBtn, syncRecentBtnSize);
        connect(recentFilesBtn, &QToolButton::clicked, this, [this, recentFilesBtn]() {
            if (!ui || !ui->menu_RecentFiles) return;
            const QPoint pos = (ui->fileToolBar->orientation() == Qt::Vertical)
                ? recentFilesBtn->mapToGlobal(QPoint(recentFilesBtn->width(), 0))
                : recentFilesBtn->mapToGlobal(QPoint(0, recentFilesBtn->height()));
            ui->menu_RecentFiles->exec(pos);
        });
        ui->fileToolBar->insertWidget(ui->action_Save, recentFilesBtn);

        auto *favFilesBtn = new QToolButton(ui->fileToolBar);
        favFilesBtn->setText(QStringLiteral("\u2661"));
        QFont favFont = favFilesBtn->font();
        favFont.setPointSize(13);
        favFilesBtn->setFont(favFont);
        favFilesBtn->setAutoRaise(true);
        favFilesBtn->setFocusPolicy(Qt::ClickFocus);
        favFilesBtn->setToolTip(tr("Favorite Files"));
        connect(favFilesBtn, &QToolButton::clicked, this, [this, favFilesBtn]() {
            if (!ui || !ui->menu_FavoriteFiles) return;
            const QPoint pos = (ui->fileToolBar->orientation() == Qt::Vertical)
                ? favFilesBtn->mapToGlobal(QPoint(favFilesBtn->width(), 0))
                : favFilesBtn->mapToGlobal(QPoint(0, favFilesBtn->height()));
            ui->menu_FavoriteFiles->exec(pos);
        });
        ui->fileToolBar->insertWidget(ui->action_Save, favFilesBtn);

        ui->fileToolBar->insertSeparator(ui->action_Save);
        ui->fileToolBar->insertAction(ui->action_Save, m_actDiffMode);
        ui->fileToolBar->insertAction(ui->action_Save, ui->action_DiffWithFile);
        auto *recentDiffBtn = new QToolButton(ui->fileToolBar);
        recentDiffBtn->setArrowType(Qt::DownArrow);
        recentDiffBtn->setAutoRaise(true);
        recentDiffBtn->setFocusPolicy(Qt::ClickFocus);
        recentDiffBtn->setToolTip(tr("Recent Diff Files"));
        auto syncRecentDiffBtnSize = [recentDiffBtn](Qt::Orientation ori) {
            if (ori == Qt::Vertical) {
                recentDiffBtn->setMinimumSize(0, 14);
                recentDiffBtn->setMaximumSize(QWIDGETSIZE_MAX, 14);
                recentDiffBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            } else {
                recentDiffBtn->setMinimumSize(16, 0);
                recentDiffBtn->setMaximumSize(16, QWIDGETSIZE_MAX);
                recentDiffBtn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
            }
        };
        syncRecentDiffBtnSize(ui->fileToolBar->orientation());
        connect(ui->fileToolBar, &QToolBar::orientationChanged, recentDiffBtn, syncRecentDiffBtnSize);
        connect(recentDiffBtn, &QToolButton::clicked, this, [this, recentDiffBtn]() {
            if (!m_recentDiffMenu) return;
            const QPoint pos = (ui->fileToolBar->orientation() == Qt::Vertical)
                ? recentDiffBtn->mapToGlobal(QPoint(recentDiffBtn->width(), 0))
                : recentDiffBtn->mapToGlobal(QPoint(0, recentDiffBtn->height()));
            m_recentDiffMenu->exec(pos);
        });
        ui->fileToolBar->insertWidget(ui->action_Save, recentDiffBtn);
        ui->fileToolBar->insertAction(ui->action_Save, ui->action_DiffWithClipboard);
        ui->fileToolBar->insertSeparator(ui->action_Save);
    }
    connect(ui->menu_FavoriteFiles, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_FavoriteFiles);
    connect(ui->action_AddThisFavorite, &QAction::triggered, this, &MainWindow::onAction_AddThisFavorite);
    connect(ui->action_gap_buffer, &QAction::triggered, this, [this]() {
        do_test_gapBuffer(this);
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
    connect(ui->action_TestDiff, &QAction::triggered, this, &MainWindow::onAction_TestDiff);
    connect(ui->action_TestCursorSync, &QAction::triggered, this, &MainWindow::onAction_TestCursorSync);
    ui->action_TestRichTextEdit->setChecked(m_useRichTextEditPreview);
    connect(ui->action_TestRichTextEdit, &QAction::toggled, this, &MainWindow::onToggleRichTextEditPreview);
    connect(ui->action_BenchmarkPushFront, &QAction::triggered, this, [this]() { onBenchmarkPushFront(4); });
    connect(ui->action_BenchmarkPushBack, &QAction::triggered, this, [this]() { onBenchmarkPushBack(4); });
    connect(ui->action_BenchmarkPushFront1000, &QAction::triggered, this, [this]() { onBenchmarkPushFront(40); });
    connect(ui->action_BenchmarkPushBack1000, &QAction::triggered, this, [this]() { onBenchmarkPushBack(40); });
    connect(ui->action_BenchmarkPaste10000, &QAction::triggered, this, [this]() { onBenchmarkPasteBreakdown(400); });
    connect(ui->action_MarkdownCheatSheet, &QAction::triggered, this, &MainWindow::onAction_MarkdownCheatSheet);
    connect(ui->action_ViCheatSheet, &QAction::triggered, this, &MainWindow::onAction_ViCheatSheet);
    connect(ui->action_MindMapCheatSheet, &QAction::triggered, this, &MainWindow::onAction_MindMapCheatSheet);
    connect(ui->action_UserAuth, &QAction::triggered, this, &MainWindow::onAction_UserAuth);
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
    setAcceptDrops(true);
    if (ui->plainTextEdit)
        ui->plainTextEdit->setAcceptDrops(false);

    // テーマ切替時にライト／ダーク用アイコンを動的生成できるよう、元アイコンを保持する
    const auto allActions = findChildren<QAction *>();
    for (QAction *act : allActions) {
        if (!act || act == m_actIgnoreCase || act == m_actRegExp)
            continue;
        if (!act->icon().isNull())
            m_origActionIcons.append({act, act->icon()});
    }
    applyThemeIcons();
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
    const ThemeColors &tc = activeColors();
    edit->setHeadingColor(tc.heading);
    edit->setEmphasisColor(tc.emphasis);
    edit->setSearchMatchColor(tc.searchMatch);
    edit->setControlMarkColor(tc.controlMark);
    edit->setLineNumBgColor(tc.lineNumBg);
    edit->setSavedLineColor(tc.savedLine);
    edit->setModifiedLineColor(tc.modifiedLine);

    auto *preview = new MarkdownPreviewQ(splitter);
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
        preview->setTableColors(tc.tableHeader, tc.tableZebra1, tc.tableZebra2);
        preview->setBlockBgColors(tc.codeBlockBg, tc.quoteBg);
        preview->setHeadingStyle(m_headingStyle, isSystemDarkMode());
        preview->setPrintMarginsMm(m_printMarginLeftMm, m_printMarginRightMm, m_printMarginTopMm, m_printMarginBottomMm);
        preview->setPrintPageFormat(m_printPageSizeId, m_printLandscape);
        preview->setPrintHeaderFooter(m_printHF);
        preview->setZoomPercent(m_previewZoomPercent);
        preview->setPageLayoutMode(m_pageLayoutMode);
    }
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

    auto *miniMap = new DiffMiniMap(splitter);
    auto *diffEdit = new TextEdit(splitter);
    diffEdit->setMarkdownHighlight(false);
    diffEdit->setEditorFont(edit->font());
    diffEdit->setLineSpacing(qRound(diffEdit->fontMetrics().height() * m_lineSpacingPercent / 100.0));
    diffEdit->setHeadingColor(tc.heading);
    diffEdit->setEmphasisColor(tc.emphasis);
    diffEdit->setSearchMatchColor(tc.searchMatch);
    diffEdit->setControlMarkColor(tc.controlMark);
    diffEdit->setLineNumBgColor(tc.lineNumBg);
    diffEdit->setSavedLineColor(tc.savedLine);
    diffEdit->setModifiedLineColor(tc.modifiedLine);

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
    connect(edit->verticalScrollBar(), &QScrollBar::valueChanged, preview, [splitter, edit, preview](int val) {
        if (splitter->property(PROP_SYNCING_SCROLL).toBool() || !edit->markdownHighlight() || edit->isDiffMode() || !preview->isVisible())
            return;
        QScrollBar *editSb = edit->verticalScrollBar();
        QScrollBar *prevSb = preview->verticalScrollBar();
        if (!editSb || !prevSb)
            return;
        ScrollSyncGuard scrollGuard(splitter);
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
    });
    connect(preview->verticalScrollBar(), &QScrollBar::valueChanged, edit, [splitter, edit, preview](int val) {
        if (splitter->property(PROP_SYNCING_SCROLL).toBool() || !edit->markdownHighlight() || edit->isDiffMode())
            return;
        QScrollBar *editSb = edit->verticalScrollBar();
        QScrollBar *prevSb = preview->verticalScrollBar();
        if (!editSb || !prevSb)
            return;
        ScrollSyncGuard scrollGuard(splitter);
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
    });
    auto *mindMap = new MindMapView(splitter);
    bindMindMapEditCallbacks(mindMap, edit);
    mindMap->setNodeClickedCallback([edit](int srcLine, bool focusEditor) {
        if (!edit) return;
        const ViewLineMgr &mgr = edit->document()->lineMgr();
        if (srcLine >= 0 && srcLine < mgr.lineCount()) {
            const int pos = static_cast<int>(mgr.lineStartPos(srcLine));
            edit->setCursorPosition(pos);
        }
        if (focusEditor)
            edit->setFocus();
    });
    auto *previewProto = new MarkdownPreview(splitter);
    previewProto->setPlaceholderText(tr("You can also make simple edits (insert/delete text) here."));
    previewProto->setFont(preview->font());
    previewProto->setBaseUrl(preview->document()->baseUrl());
    previewProto->setTableColors(tc.tableHeader, tc.tableZebra1, tc.tableZebra2);
    previewProto->setBlockBgColors(tc.codeBlockBg, tc.quoteBg);
    previewProto->setHeadingStyle(m_headingStyle, isSystemDarkMode());
    previewProto->setZoomPercent(m_previewZoomPercent);
    previewProto->setPrintMarginsMm(m_printMarginLeftMm, m_printMarginRightMm, m_printMarginTopMm, m_printMarginBottomMm);
    previewProto->setPrintPageFormat(m_printPageSizeId, m_printLandscape);
    previewProto->setPrintColumns(m_printColumns);
    previewProto->setJustifyBody(m_justifyBody);
    previewProto->setJaEnSpacingDiv(m_jaEnSpacingDiv);
    previewProto->setHangingPunctuation(m_hangingPunctuation);
    previewProto->setLineEndHalfWidth(m_lineEndHalfWidth);
    previewProto->setLineSpacingPercent(m_previewLineSpacingPercent);
    previewProto->setKnuthPlassEnabled(m_knuthPlassEnabled);
    previewProto->setPrintHeaderFooter(m_printHF);
    previewProto->setPageLayoutMode(m_pageLayoutMode);
    previewProto->setCheckboxToggledCallback([edit](int line, bool checked) {
        edit->toggleCheckboxAtLine(line, checked);
    });
    previewProto->setEditCallback([edit](int srcStart, int srcEnd, const QString &text) {
        edit->applyPreviewEdit(srcStart, srcEnd, text);
    });
    previewProto->setUndoRedoCallback([edit](bool isRedo) {
        if (isRedo)
            edit->redo();
        else
            edit->undo();
    });
    previewProto->setIndentCallback([edit](bool unindent) {
        if (unindent)
            edit->unindent();
        else
            edit->indent();
    });
    connect(edit->verticalScrollBar(), &QScrollBar::valueChanged, previewProto, [splitter, edit, previewProto](int val) {
        if (splitter->property(PROP_SYNCING_SCROLL).toBool() || !edit->markdownHighlight() || edit->isDiffMode() || !previewProto->isVisible())
            return;
        QScrollBar *editSb = edit->verticalScrollBar();
        QScrollBar *prevSb = previewProto->verticalScrollBar();
        if (!editSb || !prevSb)
            return;
        ScrollSyncGuard scrollGuard(splitter);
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
            previewProto->scrollToSourceLine(ln, frac);
        }
    });
    connect(previewProto->verticalScrollBar(), &QScrollBar::valueChanged, edit, [splitter, edit, previewProto](int val) {
        if (splitter->property(PROP_SYNCING_SCROLL).toBool() || !edit->markdownHighlight() || edit->isDiffMode() || !previewProto->isVisible())
            return;
        QScrollBar *editSb = edit->verticalScrollBar();
        QScrollBar *prevSb = previewProto->verticalScrollBar();
        if (!editSb || !prevSb)
            return;
        ScrollSyncGuard scrollGuard(splitter);
        if (prevSb->maximum() <= 0 || val <= prevSb->minimum()) {
            editSb->setValue(editSb->minimum());
        } else if (val >= prevSb->maximum()) {
            editSb->setValue(editSb->maximum());
        } else {
            int srcLine = 0;
            qreal frac = 0.0;
            if (previewProto->topSourceLine(srcLine, frac)) {
                const ViewLineMgr &mgr = edit->document()->lineMgr();
                const int clampedLine = qBound(0, srcLine, qMax(0, mgr.lineCount() - 1));
                const int firstVl = mgr.lineToViewLine(clampedLine);
                const int nVl = mgr.viewLineCountIn(clampedLine);
                const int targetVl = firstVl + qBound(0, static_cast<int>(frac * nVl), qMax(0, nVl - 1));
                editSb->setValue(qBound(editSb->minimum(), targetVl, editSb->maximum()));
            }
        }
    });
    splitter->addWidget(edit);
    splitter->addWidget(preview);
    splitter->addWidget(miniMap);
    splitter->addWidget(diffEdit);
    splitter->addWidget(mindMap);
    splitter->addWidget(previewProto);
    miniMap->hide();
    diffEdit->hide();
    mindMap->hide();
    splitter->setCollapsible(2, false);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setStretchFactor(3, 1);
    splitter->setStretchFactor(4, 1);
    splitter->setStretchFactor(5, 1);
    if (m_useRichTextEditPreview) {
        preview->hide();
        previewProto->show();
        splitter->setSizes({1000, 0, 0, 0, 0, 1000});
    } else {
        previewProto->hide();
        splitter->setSizes({1000, 1000, 0, 0, 0, 0});
    }
    splitter->setProperty(PROP_FILE_PATH, filePath);
    splitter->setProperty(PROP_BASE_TITLE, title);
    splitter->setProperty(PROP_DIFF_MODE, false);
    splitter->setProperty(PROP_MINDMAP_MODE, false);

    bindTabToWindow(splitter);

    int index = m_tabWidget->addTab(splitter, title);
    if (!filePath.isEmpty())
        m_tabWidget->setTabToolTip(index, filePath);
    m_tabWidget->setCurrentIndex(index);
    updateOutlineForTab(splitter);
    return edit;
}

void MainWindow::bindTabToWindow(QSplitter *splitter)
{
    if (!splitter || splitter->count() < 5)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0));
    auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1));
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(3));
    auto *mindMap = dynamic_cast<MindMapView *>(splitter->widget(4));
    if (!edit || !preview || !diffEdit || !mindMap)
        return;

    edit->setViEnabled(m_viKeybind);
    edit->setAutoSvgCompleter(m_autoSvgCompleter);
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
        [this]() { return m_tabWidget ? saveTab(m_tabWidget->currentIndex()) : false; },
        [this](ViMode mode, bool thick) { syncKeisenActionsFromVi(mode == ViMode::Keisen, thick); },
        [this](int delta, int absIdx) {
            if (!m_tabWidget || m_tabWidget->count() == 0) return;
            const int n = m_tabWidget->count();
            if (absIdx >= 0) {
                if (absIdx < n)
                    m_tabWidget->setCurrentIndex(absIdx);
            } else if (delta != 0) {
                const int cur = m_tabWidget->currentIndex();
                const int next = ((cur + delta) % n + n) % n;
                m_tabWidget->setCurrentIndex(next);
            }
        },
        [this, splitter](const QString &rawPath) {
            const QString trimmed = rawPath.trimmed();
            if (trimmed.isEmpty()) return;
            const QString curFp = splitter ? splitter->property(PROP_FILE_PATH).toString() : QString();
            const QString baseDir = !curFp.isEmpty()
                ? QFileInfo(curFp).absolutePath()
                : (!m_lastDir.isEmpty() ? m_lastDir : QDir::currentPath());
            QString cand = QFileInfo(trimmed).isAbsolute()
                ? QDir::cleanPath(trimmed)
                : QDir::cleanPath(QDir(baseDir).filePath(trimmed));
            if (!QFileInfo::exists(cand) && QFileInfo(cand).suffix().isEmpty()) {
                const QString withMd = cand + QStringLiteral(".md");
                if (QFileInfo::exists(withMd))
                    cand = withMd;
            }
            if (QFileInfo::exists(cand) && QFileInfo(cand).isFile()) {
                openFile(cand);
            } else {
                statusBar()->showMessage(tr("File not found: %1").arg(trimmed), 4000);
            }
        }
    });

    preview->setFontSizeChangeCallback([this](int delta) {
        const int newSize = qBound(3, m_previewFontSize + delta, 64);
        if (newSize != m_previewFontSize) {
            applyPreviewFont(m_previewFontFamily, newSize);
            QSettings settings;
            settings.setValue(KEY_PREVIEW_FONT_SIZE, m_previewFontSize);
        }
        statusBar()->showMessage(tr("Preview Font Size: %1 pt").arg(m_previewFontSize), 5000);
    });
    preview->setZoomChangeCallback([this](int deltaPercent) {
        const int newZoom = (deltaPercent == 0) ? 100 : qBound(10, m_previewZoomPercent + deltaPercent, 300);
        if (newZoom != m_previewZoomPercent)
            applyPreviewZoom(newZoom);
        statusBar()->showMessage(tr("Preview Zoom: %1%").arg(m_previewZoomPercent), 5000);
    });
    preview->setLinkHoveredCallback([this](const QString &href) {
        if (href.isEmpty())
            statusBar()->clearMessage();
        else
            statusBar()->showMessage(href);
    });
    preview->setAnchorJumpedCallback([this, splitter](int fromPos, int toPos) {
        recordJump(splitter, fromPos, splitter, toPos);
    });
    if (splitter->count() >= 6) {
        if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5))) {
            proto->setFontSizeChangeCallback([this](int delta) {
                const int newSize = qBound(3, m_previewFontSize + delta, 64);
                if (newSize != m_previewFontSize) {
                    applyPreviewFont(m_previewFontFamily, newSize);
                    QSettings settings;
                    settings.setValue(KEY_PREVIEW_FONT_SIZE, m_previewFontSize);
                }
                statusBar()->showMessage(tr("Preview Font Size: %1 pt").arg(m_previewFontSize), 5000);
            });
            proto->setZoomChangeCallback([this](int deltaPercent) {
                const int newZoom = (deltaPercent == 0) ? 100 : qBound(10, m_previewZoomPercent + deltaPercent, 300);
                if (newZoom != m_previewZoomPercent)
                    applyPreviewZoom(newZoom);
                statusBar()->showMessage(tr("Preview Zoom: %1%").arg(m_previewZoomPercent), 5000);
            });
            proto->setLinkHoveredCallback([this](const QString &href) {
                if (href.isEmpty())
                    statusBar()->clearMessage();
                else
                    statusBar()->showMessage(href);
            });
            proto->setAnchorJumpedCallback([this, splitter](int fromPos, int toPos) {
                recordJump(splitter, fromPos, splitter, toPos);
            });
        }
    }

    auto syncingCursor = std::make_shared<bool>(false);
    edit->setTextChangedCallback([this, splitter, edit, preview, syncingCursor]() {
        if (m_loadingFile)
            return;
        if (edit->isDiffMode()) {
            scheduleDiffUpdate(splitter);
        } else {
            bool headingsChanged = false;
            if (edit->markdownHighlight()) {
                const TextCursor tc = edit->textCursor();
                const int hintLine = (edit->editedLineHint() >= 0)
                    ? edit->editedLineHint()
                    : edit->document()->lineMgr().lineAtPos(tc.position());
                headingsChanged = true;
                const bool prevSyncing = *syncingCursor;
                *syncingCursor = true;
                if (m_useRichTextEditPreview && splitter->count() >= 6) {
                    if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                        proto->updateMarkdown(edit->document(), hintLine, &headingsChanged);
                } else {
                    preview->updateMarkdown(edit->document(), hintLine, &headingsChanged);
                }
                if (!prevSyncing) {
                    ScrollSyncGuard scrollGuard(splitter);
                    const int srcPos = static_cast<int>(tc.position());
                    const int srcAnc = tc.hasSelection() ? static_cast<int>(tc.anchor()) : -1;
                    if (m_useRichTextEditPreview && splitter->count() >= 6) {
                        if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                            proto->setCursorFromSrcPos(srcPos, srcAnc);
                    } else {
                        preview->setCursorFromSrcPos(srcPos, srcAnc);
                    }
                }
                *syncingCursor = prevSyncing;
            }
            if (headingsChanged)
                updateOutlineForTab(splitter);
        }
        if (splitter->property(PROP_MINDMAP_MODE).toBool()
            || (m_fullScreenMindMapView && m_fullScreenMindMapTab == splitter))
            updateMindMapForTab(splitter);
        updateUndoRedoEnabled();
        updateTabTitle(splitter);
    });
    edit->setLayoutChangedCallback([this, splitter, edit]() {
        if (edit->isDiffMode())
            scheduleDiffUpdate(splitter);
    });
    edit->setApplyDiffHunkCallback([this, splitter](bool fromRight, int dispRow) {
        applyDiffHunk(splitter, fromRight, dispRow);
    });
    edit->setReflectDiffWordCallback([this, splitter](int srcLine, int rangeIdx, bool reverse) {
        reflectDiffWord(splitter, false, srcLine, rangeIdx, reverse);
    });
    edit->setPeerDiffWordCallback([diffEdit](int peerLine, int peerStart, int peerLen) -> QString {
        if (!diffEdit || !diffEdit->document() || peerLine < 0 || peerStart < 0 || peerLen <= 0)
            return QString();
        const ViewLineMgr &mgr = diffEdit->document()->lineMgr();
        if (peerLine >= mgr.lineCount())
            return QString();
        QString s = diffEdit->document()->findBlockByNumber(peerLine).text();
        if (s.endsWith(QChar('\n'))) s.chop(1);
        if (s.endsWith(QChar('\r'))) s.chop(1);
        if (peerStart + peerLen > s.size())
            return QString();
        return s.mid(peerStart, peerLen);
    });
    edit->setCursorChangedCallback([this, splitter, edit, preview, syncingCursor]() {
        if (*syncingCursor)
            return;
        if (edit->isDiffMode()) {
            if (m_diffTimer && m_diffTimer->isActive())
                return;
            if (auto *de = (splitter && splitter->count() >= 4) ? dynamic_cast<TextEdit *>(splitter->widget(3)) : nullptr) {
                *syncingCursor = true;
                syncDiffPeerCursor(edit, de);
                *syncingCursor = false;
            }
            return;
        }
        if (!edit->markdownHighlight())
            return;
        if (splitter->property(PROP_MINDMAP_MODE).toBool() && splitter->count() >= 5) {
            if (auto *mm = dynamic_cast<MindMapView *>(splitter->widget(4))) {
                const int ln = edit->document()->lineMgr().lineAtPos(edit->textCursor().position());
                mm->setActiveLine(ln);
            }
        }
        *syncingCursor = true;
        {
            ScrollSyncGuard scrollGuard(splitter);
            const TextCursor tc = edit->textCursor();
            const int srcPos = static_cast<int>(tc.position());
            const int srcAnc = tc.hasSelection() ? static_cast<int>(tc.anchor()) : -1;
            if (m_useRichTextEditPreview && splitter && splitter->count() >= 6) {
                if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                    proto->setCursorFromSrcPos(srcPos, srcAnc);
            } else {
                preview->setCursorFromSrcPos(srcPos, srcAnc);
            }
        }
        *syncingCursor = false;
    });
    QObject::disconnect(preview, &QTextEdit::cursorPositionChanged, edit, nullptr);
    connect(preview, &QTextEdit::cursorPositionChanged, edit, [splitter, edit, preview, syncingCursor]() {
        if (*syncingCursor || !edit->markdownHighlight() || edit->isDiffMode() || !preview->isVisible())
            return;
        *syncingCursor = true;
        {
            ScrollSyncGuard scrollGuard(splitter);
            const QTextCursor pc = preview->textCursor();
            const int srcPos = preview->currentSrcPos();
            const int srcAnchor = pc.hasSelection() ? preview->prvToSrcPos(pc.anchor()) : -1;
            edit->setCursorPosition(srcPos, srcAnchor);
            edit->ensureCursorVisible();
        }
        *syncingCursor = false;
    });
    if (splitter->count() >= 6) {
        if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5))) {
            QObject::disconnect(proto, &RichTextEdit::cursorPositionChanged, edit, nullptr);
            connect(proto, &RichTextEdit::cursorPositionChanged, edit, [splitter, edit, proto, syncingCursor]() {
                if (*syncingCursor || !edit->markdownHighlight() || edit->isDiffMode() || !proto->isVisible())
                    return;
                *syncingCursor = true;
                {
                    ScrollSyncGuard scrollGuard(splitter);
                    const int srcPos = proto->currentSrcPos();
                    const int srcAnchor = proto->hasSelection() ? proto->currentSrcAnchor() : -1;
                    edit->setCursorPosition(srcPos, srcAnchor);
                    edit->ensureCursorVisible();
                }
                *syncingCursor = false;
            });
        }
    }
    edit->setFontSizeChangeCallback([this](int delta) {
        const int newSize = qBound(3, m_editorFontSize + delta, 64);
        if (newSize != m_editorFontSize) {
            applyEditorFont(m_editorFontFamily, newSize);
            QSettings settings;
            settings.setValue(KEY_EDITOR_FONT_SIZE, m_editorFontSize);
        }
        statusBar()->showMessage(tr("Editor Font Size: %1 pt").arg(m_editorFontSize), 5000);
    });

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
    diffEdit->setApplyDiffHunkCallback([this, splitter](bool fromRight, int dispRow) {
        applyDiffHunk(splitter, fromRight, dispRow);
    });
    diffEdit->setReflectDiffWordCallback([this, splitter](int srcLine, int rangeIdx, bool reverse) {
        reflectDiffWord(splitter, true, srcLine, rangeIdx, reverse);
    });
    diffEdit->setPeerDiffWordCallback([edit](int peerLine, int peerStart, int peerLen) -> QString {
        if (!edit || !edit->document() || peerLine < 0 || peerStart < 0 || peerLen <= 0)
            return QString();
        const ViewLineMgr &mgr = edit->document()->lineMgr();
        if (peerLine >= mgr.lineCount())
            return QString();
        QString s = edit->document()->findBlockByNumber(peerLine).text();
        if (s.endsWith(QChar('\n'))) s.chop(1);
        if (s.endsWith(QChar('\r'))) s.chop(1);
        if (peerStart + peerLen > s.size())
            return QString();
        return s.mid(peerStart, peerLen);
    });
    diffEdit->setCursorChangedCallback([this, edit, diffEdit, syncingCursor]() {
        if (*syncingCursor || !diffEdit->isDiffMode() || (m_diffTimer && m_diffTimer->isActive()))
            return;
        *syncingCursor = true;
        syncDiffPeerCursor(diffEdit, edit);
        *syncingCursor = false;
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

    mindMap->setViKeybind(m_viKeybind);
    mindMap->setStatusMessageCallback([this](const QString &msg) {
        if (msg.isEmpty())
            statusBar()->clearMessage();
        else
            statusBar()->showMessage(msg);
    });
}

QWidget *MainWindow::detachTabAt(int index, QString &outTitle, QString &outToolTip)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return nullptr;
    QWidget *w = m_tabWidget->widget(index);
    if (!w)
        return nullptr;

    if (m_fullScreenMindMapTab == w && m_fullScreenMindMapWin)
        m_fullScreenMindMapWin->close();
    if (m_pendingDiffTab == w) {
        if (m_diffTimer)
            m_diffTimer->stop();
        m_pendingDiffTab = nullptr;
    }
    for (int i = m_tabHistory.size() - 1; i >= 0; --i) {
        if (!m_tabHistory[i] || m_tabHistory[i] == w)
            m_tabHistory.removeAt(i);
    }
    for (int i = m_jumpHistory.size() - 1; i >= 0; --i) {
        if (!m_jumpHistory[i].tab || m_jumpHistory[i].tab == w) {
            m_jumpHistory.removeAt(i);
            if (m_jumpHistoryIdx >= i)
                --m_jumpHistoryIdx;
        }
    }
    if (m_jumpHistory.isEmpty())
        m_jumpHistoryIdx = -1;
    else
        m_jumpHistoryIdx = qBound(0, m_jumpHistoryIdx, static_cast<int>(m_jumpHistory.size()) - 1);

    const QString oldPath = w->property(PROP_FILE_PATH).toString();
    outTitle = m_tabWidget->tabText(index);
    outToolTip = m_tabWidget->tabToolTip(index);
    removeOutlineForTab(w);
    m_tabWidget->removeTab(index);
    if (!oldPath.isEmpty())
        unwatchFilePath(oldPath);
    w->setParent(nullptr);
    return w;
}

void MainWindow::attachDetachedTab(QWidget *tab, const QString &title, const QString &toolTip, int insertIndex)
{
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || !m_tabWidget)
        return;

    bindTabToWindow(splitter);
    const int idx = (insertIndex >= 0 && insertIndex <= m_tabWidget->count())
        ? m_tabWidget->insertTab(insertIndex, splitter, title)
        : m_tabWidget->addTab(splitter, title);
    if (!toolTip.isEmpty())
        m_tabWidget->setTabToolTip(idx, toolTip);
    const QString fp = splitter->property(PROP_FILE_PATH).toString();
    if (!fp.isEmpty())
        watchFilePath(fp);
    updateOutlineForTab(splitter);
    updateTabTitle(splitter);
    activateTab(idx);
}

void MainWindow::onTabDraggedOut(int index, const QPoint &globalPos)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return;

    QWidget *targetWidget = QApplication::widgetAt(globalPos);
    MainWindow *targetWin = targetWidget ? qobject_cast<MainWindow *>(targetWidget->window()) : nullptr;
    if (targetWin == this)
        return;

    if (targetWin) {
        int insertIdx = -1;
        if (targetWin->m_tabWidget) {
            QTabBar *dstBar = targetWin->m_tabWidget->tabBar();
            const QPoint barPos = dstBar->mapFromGlobal(globalPos);
            if (dstBar->rect().adjusted(-10, -20, 10, 20).contains(barPos)) {
                const int hit = dstBar->tabAt(barPos);
                if (hit >= 0)
                    insertIdx = (barPos.x() > dstBar->tabRect(hit).center().x()) ? (hit + 1) : hit;
            }
        }
        QString title, tip;
        QWidget *tab = detachTabAt(index, title, tip);
        if (tab) {
            targetWin->attachDetachedTab(tab, title, tip, insertIdx);
            if (m_tabWidget && m_tabWidget->count() == 0) {
                close();
                targetWin->raise();
                targetWin->activateWindow();
            }
        }
        return;
    }

    //	ウィンドウ外（何もない場所）にドロップ → 新規 MainWindow を開いてタブを移動
    QString title, tip;
    QWidget *tab = detachTabAt(index, title, tip);
    if (!tab)
        return;

    auto *newWin = new MainWindow();
    newWin->setAttribute(Qt::WA_DeleteOnClose, true);
    if (newWin->m_tabWidget && newWin->m_tabWidget->count() == 1) {
        QWidget *initTab = newWin->m_tabWidget->widget(0);
        TextEdit *initEdit = newWin->textEditAt(0);
        if (initTab && initEdit
            && initTab->property(PROP_FILE_PATH).toString().isEmpty()
            && !initEdit->document()->isModified()
            && initEdit->document()->characterCount() == 0) {
            newWin->closeTabForce(0);
        }
    }
    QPoint winPos = globalPos - QPoint(80, 20);
    if (QScreen *scr = QGuiApplication::screenAt(globalPos)) {
        const QRect avail = scr->availableGeometry();
        winPos.setX(qBound(avail.left(), winPos.x(), qMax(avail.left(), avail.right() - 200)));
        winPos.setY(qBound(avail.top(), winPos.y(), qMax(avail.top(), avail.bottom() - 100)));
    }
    newWin->move(winPos);
    newWin->show();
    newWin->attachDetachedTab(tab, title, tip, 0);
    if (m_tabWidget && m_tabWidget->count() == 0) {
        close();
        newWin->raise();
        newWin->activateWindow();
    }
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

MarkdownPreviewQ *MainWindow::currentPreviewEdit() const
{
    if (!m_tabWidget)
        return nullptr;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    return splitter ? dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)) : nullptr;
}

MarkdownPreview *MainWindow::currentRichPreview() const
{
    if (!m_tabWidget)
        return nullptr;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    return (splitter && splitter->count() >= 6) ? dynamic_cast<MarkdownPreview *>(splitter->widget(5)) : nullptr;
}

MindMapView *MainWindow::currentMindMapView() const
{
    if (!m_tabWidget)
        return nullptr;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    return (splitter && splitter->count() >= 5) ? dynamic_cast<MindMapView *>(splitter->widget(4)) : nullptr;
}

void MainWindow::bindMindMapEditCallbacks(MindMapView *mindMap, TextEdit *edit)
{
    if (!mindMap || !edit)
        return;
    QPointer<TextEdit> pEdit(edit);
    mindMap->setViKeybind(m_viKeybind);
    mindMap->setUndoRedoCallback([pEdit](bool isRedo) {
        if (!pEdit) return;
        if (isRedo)
            pEdit->redo();
        else
            pEdit->undo();
    });
    mindMap->setNodeEditedCallback([pEdit](int srcLine, const QString &newLineText) {
        if (!pEdit) return;
        TextDocument *doc = pEdit->document();
        const ViewLineMgr &mgr = doc->lineMgr();
        if (srcLine < 0) {
            const QString insertText = (doc->characterCount() == 0)
                ? newLineText
                : (newLineText + QLatin1Char('\n'));
            pEdit->applyPreviewEdit(0, 0, insertText);
            return;
        }
        if (srcLine >= mgr.lineCount())
            return;
        const int startPos = static_cast<int>(mgr.lineStartPos(srcLine));
        const QString oldLine = doc->findBlockByNumber(srcLine).text();
        int len = static_cast<int>(oldLine.size());
        if (len > 0 && oldLine[len - 1] == QChar('\n')) --len;
        if (len > 0 && oldLine[len - 1] == QChar('\r')) --len;
        pEdit->applyPreviewEdit(startPos, startPos + len, newLineText);
    });
    mindMap->setLineInsertedCallback([pEdit](int insertLine, const QString &lineText) {
        if (!pEdit) return;
        TextDocument *doc = pEdit->document();
        const ViewLineMgr &mgr = doc->lineMgr();
        const int lineCount = mgr.lineCount();
        if (doc->characterCount() == 0) {
            pEdit->applyPreviewEdit(0, 0, lineText);
            return;
        }
        if (insertLine <= 0) {
            pEdit->applyPreviewEdit(0, 0, lineText + QLatin1Char('\n'));
        } else if (insertLine < lineCount) {
            const int pos = static_cast<int>(mgr.lineStartPos(insertLine));
            pEdit->applyPreviewEdit(pos, pos, lineText + QLatin1Char('\n'));
        } else {
            const int endPos = static_cast<int>(doc->characterCount());
            const QString lastLine = doc->findBlockByNumber(lineCount - 1).text();
            const bool endsWithNl = lastLine.endsWith(QChar('\n'));
            const QString ins = endsWithNl
                ? (lineText + QLatin1Char('\n'))
                : (QLatin1Char('\n') + lineText);
            pEdit->applyPreviewEdit(endPos, endPos, ins);
        }
    });
    mindMap->setLinesDeletedCallback([pEdit](int startLine, int endLine) {
        if (!pEdit) return;
        TextDocument *doc = pEdit->document();
        const ViewLineMgr &mgr = doc->lineMgr();
        const int lineCount = mgr.lineCount();
        if (lineCount <= 0 || startLine < 0 || endLine < startLine)
            return;
        const int sLine = qBound(0, startLine, lineCount - 1);
        const int eLine = qBound(sLine, endLine, lineCount - 1);
        int startPos = static_cast<int>(mgr.lineStartPos(sLine));
        int endPos = 0;
        if (eLine + 1 < lineCount) {
            endPos = static_cast<int>(mgr.lineStartPos(eLine + 1));
        } else {
            endPos = static_cast<int>(doc->characterCount());
            if (sLine > 0 && startPos > 0)
                --startPos;	//	最終行削除時は直前の改行も削除
        }
        if (endPos > startPos)
            pEdit->applyPreviewEdit(startPos, endPos, QString());
    });
}

void MainWindow::updateMindMapForTab(QWidget *tab)
{
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 5)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0));
    auto *mm = dynamic_cast<MindMapView *>(splitter->widget(4));
    if (!edit || !mm)
        return;
    QString docTitle = splitter->property(PROP_BASE_TITLE).toString();
    if (docTitle.isEmpty() && m_tabWidget) {
        const int idx = m_tabWidget->indexOf(tab);
        if (idx >= 0) docTitle = m_tabWidget->tabText(idx);
    }
    const QString fp = splitter->property(PROP_FILE_PATH).toString();
    const QString baseDir = fp.isEmpty() ? QDir::currentPath() : QFileInfo(fp).absolutePath();
    const QString mdText = edit->toPlainText();
    const int ln = edit->document()->lineMgr().lineAtPos(edit->textCursor().position());
    if (splitter->property(PROP_MINDMAP_MODE).toBool()) {
        mm->setMarkdown(mdText, docTitle, baseDir);
        mm->setActiveLine(ln);
    }
    if (m_fullScreenMindMapView && m_fullScreenMindMapTab == tab) {
        m_fullScreenMindMapView->setMarkdown(mdText, docTitle, baseDir);
        m_fullScreenMindMapView->setActiveLine(ln);
    }
}

void MainWindow::onFullScreenMindMapMode()
{
    if (m_fullScreenMindMapWin) {
        m_fullScreenMindMapWin->close();
        return;
    }
    if (!m_tabWidget)
        return;
    QWidget *tab = m_tabWidget->currentWidget();
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 5)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0));
    if (!edit)
        return;

    auto *win = new FullScreenMindMapWindow(isSystemDarkMode(), this);
    MindMapView *mm = win->mindMapView();
    bindMindMapEditCallbacks(mm, edit);
    QPointer<FullScreenMindMapWindow> pWin(win);
    QPointer<TextEdit> pEdit(edit);
    mm->setStatusMessageCallback([pWin](const QString &msg) {
        if (pWin)
            pWin->setStatusMessage(msg);
    });
    mm->setNodeClickedCallback([pEdit](int srcLine, bool /*focusEditor*/) {
        if (!pEdit) return;
        const ViewLineMgr &mgr = pEdit->document()->lineMgr();
        if (srcLine >= 0 && srcLine < mgr.lineCount()) {
            const int pos = static_cast<int>(mgr.lineStartPos(srcLine));
            pEdit->setCursorPosition(pos);
        }
    });
    win->setSaveCallback([this, pWin]() {
        onSave();
        if (pWin) {
            pWin->setStatusMessage(tr("Saved"));
            QTimer::singleShot(2000, pWin, [pWin]() {
                if (pWin)
                    pWin->setStatusMessage(QString());
            });
        }
    });

    m_fullScreenMindMapWin = win;
    m_fullScreenMindMapView = mm;
    m_fullScreenMindMapTab = splitter;

    connect(win, &QObject::destroyed, this, [this]() {
        QWidget *tabPtr = m_fullScreenMindMapTab;
        m_fullScreenMindMapWin = nullptr;
        m_fullScreenMindMapView = nullptr;
        m_fullScreenMindMapTab = nullptr;
        if (tabPtr && m_tabWidget && m_tabWidget->currentWidget() == tabPtr) {
            if (tabPtr->property(PROP_MINDMAP_MODE).toBool()) {
                if (MindMapView *curMm = currentMindMapView())
                    curMm->setFocus();
            } else if (TextEdit *curEdit = currentTextEdit()) {
                curEdit->setFocus();
            }
        }
    });

    updateMindMapForTab(splitter);
    if (QScreen *scr = screen())
        win->setGeometry(scr->geometry());
    win->showFullScreen();
    win->activateWindow();
    win->raise();
    const int curLine = edit->document()->lineMgr().lineAtPos(edit->textCursor().position());
    mm->resetView();
    mm->focusWithLine(curLine);
    QTimer::singleShot(0, mm, [mm, curLine]() {
        mm->resetView();
        mm->focusWithLine(curLine);
    });
}

void MainWindow::onToggleMindMapMode(bool checked)
{
    if (!m_tabWidget)
        return;
    QWidget *tab = m_tabWidget->currentWidget();
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 5)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0));
    auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1));
    auto *mm = dynamic_cast<MindMapView *>(splitter->widget(4));
    auto *previewProto = (splitter->count() >= 6) ? dynamic_cast<MarkdownPreview *>(splitter->widget(5)) : nullptr;
    if (!edit || !preview || !mm)
        return;

    if (checked && splitter->property(PROP_DIFF_MODE).toBool()) {
        if (m_actDiffMode)
            m_actDiffMode->setChecked(false);
        else
            onToggleDiffMode(false);
        if (splitter->property(PROP_DIFF_MODE).toBool()) {
            if (m_actMindMapMode) {
                const QSignalBlocker sb(m_actMindMapMode);
                m_actMindMapMode->setChecked(false);
            }
            return;
        }
    }

    splitter->setProperty(PROP_MINDMAP_MODE, checked);
    if (checked) {
        preview->hide();
        if (previewProto) previewProto->hide();
        mm->show();
        updateMindMapForTab(splitter);
        mm->resetView();
        const int w = qMax(200, splitter->width());
        splitter->setSizes({w / 2, 0, 0, 0, w - w / 2, 0});
    } else {
        mm->hide();
        syncPreviewPaneVisibility(splitter);
    }
}

void MainWindow::syncPreviewPaneVisibility(QSplitter *splitter)
{
    if (!splitter || splitter->count() < 6)
        return;
    if (splitter->property(PROP_DIFF_MODE).toBool() || splitter->property(PROP_MINDMAP_MODE).toBool())
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0));
    auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1));
    auto *previewProto = dynamic_cast<MarkdownPreview *>(splitter->widget(5));
    if (!edit || !preview || !previewProto)
        return;

    const int w = qMax(200, splitter->width());
    if (!edit->markdownHighlight()) {
        preview->hide();
        previewProto->hide();
        splitter->setSizes({w, 0, 0, 0, 0, 0});
    } else if (m_useRichTextEditPreview) {
        preview->hide();
        previewProto->setFont(preview->font());
        previewProto->setBaseUrl(preview->document()->baseUrl());
        previewProto->setHeadingStyle(m_headingStyle, isSystemDarkMode());
        previewProto->setZoomPercent(m_previewZoomPercent);
        previewProto->setPrintMarginsMm(m_printMarginLeftMm, m_printMarginRightMm, m_printMarginTopMm, m_printMarginBottomMm);
        previewProto->setPrintPageFormat(m_printPageSizeId, m_printLandscape);
        previewProto->setPrintHeaderFooter(m_printHF);
        previewProto->setPageLayoutMode(m_pageLayoutMode);
        previewProto->setMarkdown(edit->document());
        const TextCursor tc = edit->textCursor();
        previewProto->setCursorFromSrcPos(
            static_cast<int>(tc.position()),
            tc.hasSelection() ? static_cast<int>(tc.anchor()) : -1);
        previewProto->show();
        splitter->setSizes({w / 2, 0, 0, 0, 0, w - w / 2});
    } else {
        previewProto->hide();
        preview->setMarkdown(edit->document());
        preview->show();
        splitter->setSizes({w / 2, w - w / 2, 0, 0, 0, 0});
    }
}

void MainWindow::onToggleRichTextEditPreview(bool checked)
{
    m_useRichTextEditPreview = checked;
    QSettings().setValue(KEY_USE_RICHTEXTEDIT_PREVIEW, m_useRichTextEditPreview);
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i)))
            syncPreviewPaneVisibility(splitter);
    }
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
        if (m_actMindMapMode) {
            const QSignalBlocker sb(m_actMindMapMode);
            m_actMindMapMode->setChecked(false);
        }
        updateUndoRedoEnabled();
        updateEncodingCombo();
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
        if (m_actMindMapMode) {
            const QSignalBlocker sb(m_actMindMapMode);
            m_actMindMapMode->setChecked(w->property(PROP_MINDMAP_MODE).toBool());
        }
    }
    setWindowTitle(m_tabWidget->tabText(index) + QStringLiteral(" - viMarkdown ") + VER_STR);
    updateUndoRedoEnabled();
    updateEncodingCombo();
    if (QWidget *w = m_tabWidget->widget(index)) {
        const QString fp = w->property(PROP_FILE_PATH).toString();
        if (!fp.isEmpty())
            updateDirBar(QFileInfo(fp).absolutePath());
    }
    if (TextEdit *edit = currentTextEdit()) {
        if (m_viKeybind)
            syncKeisenActionsFromVi(edit->viEngine()->mode() == ViMode::Keisen, edit->viEngine()->isKeisenThick());
        edit->setFocus();
    }
}

void MainWindow::setupEncodingCombo()
{
    m_encodingCombo = new QComboBox(this);
    m_encodingCombo->setFrame(false);
    m_encodingCombo->setFocusPolicy(Qt::NoFocus);	//	エディタからフォーカスを奪わない
    m_encodingCombo->setStyleSheet(QStringLiteral("QComboBox { background: transparent; padding: 0px 5px; }"));
    m_encodingCombo->addItem(QStringLiteral("UTF-8"),              static_cast<int>(QStringConverter::Utf8) * 2);
    m_encodingCombo->addItem(QStringLiteral("UTF-8 with BOM"),     static_cast<int>(QStringConverter::Utf8) * 2 + 1);
    m_encodingCombo->addItem(QStringLiteral("UTF-16 LE"),          static_cast<int>(QStringConverter::Utf16LE) * 2);
    m_encodingCombo->addItem(QStringLiteral("UTF-16 LE with BOM"), static_cast<int>(QStringConverter::Utf16LE) * 2 + 1);
    m_encodingCombo->addItem(QStringLiteral("UTF-16 BE"),          static_cast<int>(QStringConverter::Utf16BE) * 2);
    m_encodingCombo->addItem(QStringLiteral("UTF-16 BE with BOM"), static_cast<int>(QStringConverter::Utf16BE) * 2 + 1);
#ifdef Q_OS_WIN
    const QString sysEncLabel = (GetACP() == 932) ? QStringLiteral("Shift-JIS") : QStringLiteral("System");
#else
    const QString sysEncLabel = QStringLiteral("System");
#endif
    m_encodingCombo->addItem(sysEncLabel,                          static_cast<int>(QStringConverter::System) * 2);
#ifdef Q_OS_WIN
    m_encodingCombo->addItem(QStringLiteral("EUC-JP"),             kEncodingEucJp * 2);
#endif
    statusBar()->addPermanentWidget(m_encodingCombo);
    connect(m_encodingCombo, &QComboBox::activated, this, &MainWindow::onEncodingChanged);
}

void MainWindow::updateEncodingCombo()
{
    if (!m_encodingCombo)
        return;
    QWidget *tab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr;
    m_encodingCombo->setEnabled(tab != nullptr);
    if (!tab)
        return;
    const int encoding = tab->property(PROP_ENCODING).isValid()
        ? tab->property(PROP_ENCODING).toInt()
        : static_cast<int>(QStringConverter::Utf8);
    const bool withBOM = tab->property(PROP_WITH_BOM).isValid()
        ? tab->property(PROP_WITH_BOM).toBool()
        : false;
    const int data = encoding * 2 + (withBOM ? 1 : 0);
    int ix = m_encodingCombo->findData(data);
    if (ix < 0)
        ix = 0;
    const QSignalBlocker sb(m_encodingCombo);
    m_encodingCombo->setCurrentIndex(ix);
}

void MainWindow::onEncodingChanged(int ix)
{
    if (!m_encodingCombo || !m_tabWidget)
        return;
    QWidget *tab = m_tabWidget->currentWidget();
    if (!tab)
        return;
    const int data = m_encodingCombo->itemData(ix).toInt();
    const int encoding = data / 2;
    const bool withBOM = (data & 1) != 0;
    tab->setProperty(PROP_ENCODING, encoding);
    tab->setProperty(PROP_WITH_BOM, withBOM);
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
    MarkdownPreviewQ *preview = currentPreviewEdit();
    MindMapView *mindMap = currentMindMapView();
    QWidget *fw = QApplication::focusWidget();
    const bool focusInEdit = edit && fw && (fw == edit || edit->isAncestorOf(fw));
    auto focusEditorAndReveal = [this](TextEdit *te) {
        if (!te) return;
        te->setFocus();
        ScrollSyncGuard syncGuard(m_tabWidget ? m_tabWidget->currentWidget() : nullptr);
        te->ensureCursorVisible();
    };
    if (diffEdit && diffEdit->isVisible()) {
        if (focusInEdit)
            focusEditorAndReveal(diffEdit);
        else if (edit)
            focusEditorAndReveal(edit);
        return;
    }
    if (mindMap && mindMap->isVisible()) {
        if (focusInEdit) {
            const int ln = edit ? edit->document()->lineMgr().lineAtPos(edit->textCursor().position()) : -1;
            mindMap->focusWithLine(ln);
        } else if (edit) {
            focusEditorAndReveal(edit);
        }
        return;
    }
    QWidget *activePreview = (m_useRichTextEditPreview && currentRichPreview())
        ? static_cast<QWidget *>(currentRichPreview())
        : static_cast<QWidget *>(preview);
    if (!edit && !activePreview)
        return;
    if (focusInEdit && activePreview && activePreview->isVisible()) {
        activePreview->setFocus();
        if (auto *rp = dynamic_cast<MarkdownPreview *>(activePreview)) {
            ScrollSyncGuard syncGuard(m_tabWidget ? m_tabWidget->currentWidget() : nullptr);
            rp->ensureCursorVisible();
        }
    } else if (edit) {
        focusEditorAndReveal(edit);
    } else if (activePreview) {
        activePreview->setFocus();
    }
}

bool MainWindow::saveDiffPeer(int index, const QString &explicitPath)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return false;
    QWidget *tab = m_tabWidget->widget(index);
    TextEdit *diffEdit = diffEditAt(index);
    if (!tab || !diffEdit)
        return false;

    QString filePath = explicitPath.isEmpty() ? tab->property(PROP_DIFF_PEER_PATH).toString() : explicitPath;
    const bool isNewPath = !explicitPath.isEmpty() || filePath.isEmpty();
    if (filePath.isEmpty()) {
        const QString defaultPath = m_lastDir.isEmpty() ? QDir::currentPath() : m_lastDir;
        filePath = QFileDialog::getSaveFileName(
            this,
            tr("Save Diff Peer File"),
            defaultPath,
            tr("Markdown Files (*.md);;Text Files (*.txt);;All Files (*)"));
        if (filePath.isEmpty())
            return false;
    }
    filePath = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
    if (findTabByFilePath(filePath) >= 0) {
        QMessageBox::warning(this, tr("Save Error"),
            tr("Cannot overwrite a file that is currently open in a tab:\n%1").arg(filePath));
        return false;
    }

    const int encoding = tab->property(PROP_DIFF_PEER_ENCODING).isValid()
        ? tab->property(PROP_DIFF_PEER_ENCODING).toInt()
        : static_cast<int>(QStringConverter::Utf8);
    const bool withBOM = tab->property(PROP_DIFF_PEER_WITH_BOM).isValid()
        ? tab->property(PROP_DIFF_PEER_WITH_BOM).toBool()
        : false;
#ifdef Q_OS_WIN
    const bool defaultCRLF = true;
#else
    const bool defaultCRLF = false;
#endif
    const bool useCRLF = tab->property(PROP_DIFF_PEER_USE_CRLF).isValid()
        ? tab->property(PROP_DIFF_PEER_USE_CRLF).toBool()
        : defaultCRLF;

    QString outText = diffEdit->toPlainText();
    if (useCRLF)
        outText.replace(QChar('\n'), QStringLiteral("\r\n"));

    QSaveFile file(filePath);
    file.setDirectWriteFallback(true);
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Save Error"),
            tr("Could not save file:\n%1\n\n%2").arg(filePath, file.errorString()));
        return false;
    }
    bool writeOk = true;
#ifdef Q_OS_WIN
    if (encoding == kEncodingEucJp) {
        const QByteArray bytes = encodeEucJpWin(outText, writeOk);
        if (writeOk && !bytes.isEmpty() && file.write(bytes) != bytes.size())
            writeOk = false;
    } else
#endif
    {
        QTextStream out(&file);
        out.setEncoding(static_cast<QStringConverter::Encoding>(encoding));
        out.setGenerateByteOrderMark(withBOM);
        out << outText;
        out.flush();
        writeOk = (out.status() == QTextStream::Ok);
    }
    if (!writeOk || !file.commit()) {
        QMessageBox::warning(this, tr("Save Error"),
            tr("Could not save file:\n%1\n\n%2").arg(filePath, file.errorString()));
        return false;
    }

    if (isNewPath) {
        const QFileInfo fi(filePath);
        tab->setProperty(PROP_DIFF_PEER_PATH, filePath);
        tab->setProperty(PROP_DIFF_PEER_LABEL, fi.fileName());
        m_lastDir = fi.absolutePath();
    }
    diffEdit->onSaved();
    updateTabTitle(tab);
    statusBar()->showMessage(tr("Saved: %1").arg(filePath), 5000);
    return true;
}

bool MainWindow::maybeSaveDiffPeer(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return true;
    QWidget *tab = m_tabWidget->widget(index);
    TextEdit *diffEdit = diffEditAt(index);
    if (!tab || !diffEdit || !tab->property(PROP_DIFF_MODE).toBool() || !diffEdit->document()->isModified())
        return true;

    m_tabWidget->setCurrentIndex(index);
    QString peerName = tab->property(PROP_DIFF_PEER_LABEL).toString();
    if (peerName.isEmpty())
        peerName = tr("Diff Peer");
    const QMessageBox::StandardButton ret = QMessageBox::warning(
        this,
        tr("Unsaved Changes"),
        tr("'%1' (diff peer) has been modified.\nDo you want to save your changes?").arg(peerName),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Save);
    if (ret == QMessageBox::Save)
        return saveDiffPeer(index);
    if (ret == QMessageBox::Discard)
        return true;
    return false;
}

bool MainWindow::maybeSaveTab(int index)
{
    TextEdit *edit = textEditAt(index);
    if (edit && edit->document()->isModified()) {
        m_tabWidget->setCurrentIndex(index);
        const QString title = m_tabWidget->tabText(index);
        const QMessageBox::StandardButton ret = QMessageBox::warning(
            this,
            tr("Unsaved Changes"),
            tr("'%1' has been modified.\nDo you want to save your changes?").arg(title),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (ret == QMessageBox::Save) {
            if (!saveTab(index))
                return false;
        } else if (ret != QMessageBox::Discard) {
            return false;
        }
    }
    return maybeSaveDiffPeer(index);
}

void MainWindow::closeTabForce(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return;
    QWidget *w = m_tabWidget->widget(index);
    const QString oldPath = w ? w->property(PROP_FILE_PATH).toString() : QString();
    if (m_pendingDiffTab == w) {
        if (m_diffTimer)
            m_diffTimer->stop();
        m_pendingDiffTab = nullptr;
    }
    removeOutlineForTab(w);
    m_tabWidget->removeTab(index);
    if (!oldPath.isEmpty())
        unwatchFilePath(oldPath);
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

void MainWindow::applyActiveThemeColors()
{
    const ThemeColors &tc = activeColors();
    applyColors(tc.heading, tc.emphasis, tc.searchMatch, tc.controlMark);
    applyLineNumColors(tc.lineNumBg, tc.savedLine, tc.modifiedLine);
    if (m_tabWidget) {
        const bool dark = isSystemDarkMode();
        for (int i = 0; i < m_tabWidget->count(); ++i) {
            if (auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i))) {
                if (auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)))
                    preview->setHeadingStyle(m_headingStyle, dark);
            }
        }
    }
    applyTableColors(tc.tableHeader, tc.tableZebra1, tc.tableZebra2);
    applyPreviewBlockBgColors(tc.codeBlockBg, tc.quoteBg);
}

void MainWindow::applyThemeIcons()
{
    const bool dark = isSystemDarkMode();
    for (const auto &entry : m_origActionIcons) {
        if (entry.first)
            entry.first->setIcon(dark ? tintIconForDarkMode(entry.second) : entry.second);
    }
    if (m_actIgnoreCase)
        m_actIgnoreCase->setIcon(makeIgnoreCaseIcon(dark));
    if (m_actRegExp)
        m_actRegExp->setIcon(makeRegExpIcon(dark));
    const QString tbStyle = dark
        ? QStringLiteral(
            "QToolButton:checked {"
            "   background-color: rgba(0, 120, 215, 90);"
            "   border: 1px solid #4aa3ff;"
            "   border-radius: 2px;"
            "   color: white;"
            "}"
            "QToolButton:hover {"
            "   background-color: rgba(255, 255, 255, 30);"
            "}")
        : QStringLiteral(
            "QToolButton:checked {"
            "   background-color: rgba(0, 120, 215, 60);"
            "   border: 1px solid #0078d7;"
            "   border-radius: 2px;"
            "   color: black;"
            "}"
            "QToolButton:hover {"
            "   background-color: rgba(0, 120, 215, 30);"
            "}");
    for (QToolBar *tb : findChildren<QToolBar *>()) {
        if (tb)
            tb->setStyleSheet(tbStyle);
    }
}

void MainWindow::applyColors(const QColor &heading, const QColor &emphasis, const QColor &searchMatch, const QColor &controlMark)
{
    ThemeColors &tc = activeColors();
    if (heading.isValid()) tc.heading = heading;
    if (emphasis.isValid()) tc.emphasis = emphasis;
    if (searchMatch.isValid()) tc.searchMatch = searchMatch;
    if (controlMark.isValid()) tc.controlMark = controlMark;
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (TextEdit *edit = textEditAt(i)) {
            edit->setHeadingColor(tc.heading);
            edit->setEmphasisColor(tc.emphasis);
            edit->setSearchMatchColor(tc.searchMatch);
            edit->setControlMarkColor(tc.controlMark);
        }
        if (TextEdit *de = diffEditAt(i)) {
            de->setHeadingColor(tc.heading);
            de->setEmphasisColor(tc.emphasis);
            de->setSearchMatchColor(tc.searchMatch);
            de->setControlMarkColor(tc.controlMark);
        }
    }
}

void MainWindow::applyLineNumColors(const QColor &bg, const QColor &saved, const QColor &modified)
{
    ThemeColors &tc = activeColors();
    if (bg.isValid()) tc.lineNumBg = bg;
    if (saved.isValid()) tc.savedLine = saved;
    if (modified.isValid()) tc.modifiedLine = modified;
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (TextEdit *edit = textEditAt(i)) {
            edit->setLineNumBgColor(tc.lineNumBg);
            edit->setSavedLineColor(tc.savedLine);
            edit->setModifiedLineColor(tc.modifiedLine);
        }
        if (TextEdit *de = diffEditAt(i)) {
            de->setLineNumBgColor(tc.lineNumBg);
            de->setSavedLineColor(tc.savedLine);
            de->setModifiedLineColor(tc.modifiedLine);
        }
    }
}

void MainWindow::applyTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2)
{
    ThemeColors &tc = activeColors();
    if (header.isValid()) tc.tableHeader = header;
    if (zebra1.isValid()) tc.tableZebra1 = zebra1;
    if (zebra2.isValid()) tc.tableZebra2 = zebra2;
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i));
        auto *edit = splitter ? dynamic_cast<TextEdit *>(splitter->widget(0)) : nullptr;
        auto *preview = splitter ? dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)) : nullptr;
        if (preview) {
            preview->setTableColors(tc.tableHeader, tc.tableZebra1, tc.tableZebra2);
            if (edit && edit->markdownHighlight())
                preview->setMarkdown(edit->document());
        }
        if (splitter && splitter->count() >= 6) {
            if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                proto->setTableColors(tc.tableHeader, tc.tableZebra1, tc.tableZebra2);
        }
    }
}

void MainWindow::applyPreviewBlockBgColors(const QColor &codeBg, const QColor &quoteBg)
{
    ThemeColors &tc = activeColors();
    if (codeBg.isValid()) tc.codeBlockBg = codeBg;
    if (quoteBg.isValid()) tc.quoteBg = quoteBg;
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i));
        if (auto *preview = splitter ? dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)) : nullptr)
            preview->setBlockBgColors(tc.codeBlockBg, tc.quoteBg);
        if (splitter && splitter->count() >= 6) {
            if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                proto->setBlockBgColors(tc.codeBlockBg, tc.quoteBg);
        }
    }
}

void MainWindow::applyHeadingStyle(const MarkdownPreview::HeadingStyle &style)
{
    m_headingStyle = style;
    if (!m_tabWidget)
        return;
    const bool dark = isSystemDarkMode();
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i));
        auto *edit = splitter ? dynamic_cast<TextEdit *>(splitter->widget(0)) : nullptr;
        auto *preview = splitter ? dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)) : nullptr;
        if (preview) {
            preview->setHeadingStyle(m_headingStyle, dark);
            if (edit && edit->markdownHighlight())
                preview->setMarkdown(edit->document());
        }
        if (splitter && splitter->count() >= 6) {
            if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                proto->setHeadingStyle(m_headingStyle, dark);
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
        auto *preview = splitter ? dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)) : nullptr;
        if (preview) {
            QFont f = preview->font();
            if (!m_previewFontFamily.isEmpty())
                f.setFamily(m_previewFontFamily);
            f.setPointSize(m_previewFontSize);
            preview->setFont(f);
            preview->document()->setDefaultFont(f);
            if (edit && edit->markdownHighlight())
                preview->setMarkdown(edit->document());
            if (splitter && splitter->count() >= 6) {
                if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5))) {
                    proto->setFont(f);
                    if (edit && edit->markdownHighlight() && m_useRichTextEditPreview)
                        proto->setMarkdown(edit->document());
                }
            }
        }
    }
}

void MainWindow::applyPreviewLineSpacing(int percent)
{
    m_previewLineSpacingPercent = qBound(0, (percent / 10) * 10, 100);
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i))) {
            if (splitter->count() >= 6) {
                if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                    proto->setLineSpacingPercent(m_previewLineSpacingPercent);
            }
        }
    }
}

void MainWindow::applyPreviewZoom(int percent)
{
    m_previewZoomPercent = qBound(10, percent, 300);
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i))) {
            if (auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)))
                preview->setZoomPercent(m_previewZoomPercent);
            if (splitter->count() >= 6) {
                if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                    proto->setZoomPercent(m_previewZoomPercent);
            }
        }
    }
}

void MainWindow::applyPrintHeaderFooter()
{
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i))) {
            if (auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1)))
                preview->setPrintHeaderFooter(m_printHF);
            if (splitter->count() >= 6) {
                if (auto *rich = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                    rich->setPrintHeaderFooter(m_printHF);
            }
        }
    }
}

QString MainWindow::currentPrintDocFileName() const
{
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty())
            return QFileInfo(filePath).fileName();
        const QString base = curTab->property(PROP_BASE_TITLE).toString();
        if (!base.isEmpty())
            return base;
    }
    return QString();
}

void MainWindow::applyOutputFont(const QString &family, int pointSize)
{
    if (!family.isEmpty())
        m_outputFontFamily = family;
    m_outputFontSize = qBound(3, pointSize, 64);
    if (ui && ui->plainTextEdit) {
        QFont f(m_outputFontFamily.isEmpty() ? QStringLiteral("Courier New") : m_outputFontFamily, m_outputFontSize);
        f.setStyleHint(QFont::Monospace);
        ui->plainTextEdit->setFont(f);
    }
}

void MainWindow::applyKeisenState(bool enabled, bool thick, bool syncActiveVi)
{
    m_keisenMode = enabled;
    m_thickKeisen = thick;
    if (m_actKeisenMode) {
        const QSignalBlocker sb(m_actKeisenMode);
        m_actKeisenMode->setChecked(m_keisenMode);
    }
    if (m_actThinKeisen) {
        const QSignalBlocker sb(m_actThinKeisen);
        m_actThinKeisen->setChecked(!m_thickKeisen);
    }
    if (m_actThickKeisen) {
        const QSignalBlocker sb(m_actThickKeisen);
        m_actThickKeisen->setChecked(m_thickKeisen);
    }
    if (m_tabWidget) {
        for (int i = 0; i < m_tabWidget->count(); ++i) {
            if (TextEdit *edit = textEditAt(i)) {
                edit->setKeisenMode(m_keisenMode);
                edit->setThickKeisen(m_thickKeisen);
            }
            if (TextEdit *de = diffEditAt(i)) {
                de->setKeisenMode(m_keisenMode);
                de->setThickKeisen(m_thickKeisen);
            }
        }
    }
    if (syncActiveVi && m_viKeybind) {
        if (TextEdit *edit = activeTextEdit())
            edit->viEngine()->setKeisenMode(m_keisenMode, m_thickKeisen, edit);
        return;
    }
    if (m_keisenMode) {
        statusBar()->showMessage(
            m_thickKeisen
                ? tr("Keisen mode (Thick): ON (Ctrl+Arrow: draw, Ctrl+Shift+Arrow: erase)")
                : tr("Keisen mode (Thin): ON (Ctrl+Arrow: draw, Ctrl+Shift+Arrow: erase)"),
            4000);
    } else {
        statusBar()->showMessage(tr("Keisen mode: OFF"), 4000);
    }
}

void MainWindow::syncKeisenActionsFromVi(bool isKeisen, bool thick)
{
    m_keisenMode = isKeisen;
    if (isKeisen)
        m_thickKeisen = thick;
    if (m_actKeisenMode) {
        const QSignalBlocker sb(m_actKeisenMode);
        m_actKeisenMode->setChecked(m_keisenMode);
    }
    if (m_actThinKeisen) {
        const QSignalBlocker sb(m_actThinKeisen);
        m_actThinKeisen->setChecked(!m_thickKeisen);
    }
    if (m_actThickKeisen) {
        const QSignalBlocker sb(m_actThickKeisen);
        m_actThickKeisen->setChecked(m_thickKeisen);
    }
    if (m_tabWidget) {
        for (int i = 0; i < m_tabWidget->count(); ++i) {
            if (TextEdit *edit = textEditAt(i)) {
                edit->setKeisenMode(m_keisenMode);
                edit->setThickKeisen(m_thickKeisen);
            }
            if (TextEdit *de = diffEditAt(i)) {
                de->setKeisenMode(m_keisenMode);
                de->setThickKeisen(m_thickKeisen);
            }
        }
    }
}

void MainWindow::onSettings(int initialTab)
{
    const int origPercent = m_lineSpacingPercent;
    const ThemeColors origLightColors = m_lightColors;
    const ThemeColors origDarkColors = m_darkColors;
    const QString origFontFamily = m_editorFontFamily;
    const int origFontSize = m_editorFontSize;
    const QString origPreviewFontFamily = m_previewFontFamily;
    const int origPreviewFontSize = m_previewFontSize;
    const int origPreviewLineSpacingPercent = m_previewLineSpacingPercent;
    const MarkdownPreview::PrintHeaderFooter origPrintHF = m_printHF;
    const MarkdownPreview::HeadingStyle origHeadingStyle = m_headingStyle;
    const QString origOutputFontFamily = m_outputFontFamily;
    const int origOutputFontSize = m_outputFontSize;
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

    auto *autoSvgCmplChk = new QCheckBox(tr("Auto-show SVG completion dialog"), generalPage);
    autoSvgCmplChk->setChecked(m_autoSvgCompleter);
    generalForm->addRow(QString(), autoSvgCmplChk);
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

    struct ColorPairEntry {
        QPushButton *lightBtn = nullptr;
        QPushButton *darkBtn = nullptr;
        QColor *lightColor = nullptr;
        QColor *darkColor = nullptr;
    };
    QVector<ColorPairEntry> colorPairs;

    auto addLightDarkHeader = [&](QFormLayout *form, QWidget *parentW) {
        auto *row = new QHBoxLayout();
        row->setContentsMargins(0, 4, 0, 0);
        auto *lblLight = new QLabel(tr("Light"), parentW);
        auto *lblDark = new QLabel(tr("Dark"), parentW);
        lblLight->setAlignment(Qt::AlignCenter);
        lblDark->setAlignment(Qt::AlignCenter);
        row->addWidget(lblLight, 1);
        row->addWidget(lblDark, 1);
        form->addRow(QString(), row);
    };

    auto addColorPairRow = [&](QFormLayout *form, QWidget *parentW, const QString &label,
                               const QString &dlgTitle, QColor &lightVal, QColor &darkVal,
                               std::function<void()> applyActiveFn) {
        auto *row = new QHBoxLayout();
        auto *btnLight = new QPushButton(parentW);
        auto *btnDark = new QPushButton(parentW);
        setColorButtonStyle(btnLight, lightVal);
        setColorButtonStyle(btnDark, darkVal);
        connect(btnLight, &QPushButton::clicked, &dlg, [&dlg, btnLight, dlgTitle, &lightVal, applyActiveFn]() {
            QColor c = QColorDialog::getColor(lightVal, &dlg, dlgTitle);
            if (c.isValid()) {
                lightVal = c;
                setColorButtonStyle(btnLight, c);
                if (!MainWindow::isSystemDarkMode())
                    applyActiveFn();
            }
        });
        connect(btnDark, &QPushButton::clicked, &dlg, [&dlg, btnDark, dlgTitle, &darkVal, applyActiveFn]() {
            QColor c = QColorDialog::getColor(darkVal, &dlg, dlgTitle);
            if (c.isValid()) {
                darkVal = c;
                setColorButtonStyle(btnDark, c);
                if (MainWindow::isSystemDarkMode())
                    applyActiveFn();
            }
        });
        row->addWidget(btnLight, 1);
        row->addWidget(btnDark, 1);
        form->addRow(label, row);
        colorPairs.push_back({btnLight, btnDark, &lightVal, &darkVal});
    };

    addLightDarkHeader(editorForm, editorGroup);
    auto applyEditorColorsNow = [this]() {
        const ThemeColors &tc = activeColors();
        applyColors(tc.heading, tc.emphasis, tc.searchMatch, tc.controlMark);
    };
    auto applyLineNumColorsNow = [this]() {
        const ThemeColors &tc = activeColors();
        applyLineNumColors(tc.lineNumBg, tc.savedLine, tc.modifiedLine);
    };
    addColorPairRow(editorForm, editorGroup, tr("Heading Color:"), tr("Select Heading Color"),
        m_lightColors.heading, m_darkColors.heading, applyEditorColorsNow);
    addColorPairRow(editorForm, editorGroup, tr("Emphasis Color:"), tr("Select Emphasis Color"),
        m_lightColors.emphasis, m_darkColors.emphasis, applyEditorColorsNow);
    addColorPairRow(editorForm, editorGroup, tr("Newline / EOF Color:"), tr("Select Newline / EOF Color"),
        m_lightColors.controlMark, m_darkColors.controlMark, applyEditorColorsNow);
    addColorPairRow(editorForm, editorGroup, tr("Search Match Color:"), tr("Select Search Match Color"),
        m_lightColors.searchMatch, m_darkColors.searchMatch, applyEditorColorsNow);
    addColorPairRow(editorForm, editorGroup, tr("Line Number Bg Color:"), tr("Select Line Number Background Color"),
        m_lightColors.lineNumBg, m_darkColors.lineNumBg, applyLineNumColorsNow);
    addColorPairRow(editorForm, editorGroup, tr("Saved Line Color:"), tr("Select Saved Line Color"),
        m_lightColors.savedLine, m_darkColors.savedLine, applyLineNumColorsNow);
    addColorPairRow(editorForm, editorGroup, tr("Unsaved Line Color:"), tr("Select Unsaved Line Color"),
        m_lightColors.modifiedLine, m_darkColors.modifiedLine, applyLineNumColorsNow);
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

    auto *previewLineSpacingSpin = new QSpinBox(previewGroup);
    previewLineSpacingSpin->setRange(0, 100);
    previewLineSpacingSpin->setSingleStep(10);
    previewLineSpacingSpin->setSuffix(QStringLiteral("%"));
    previewLineSpacingSpin->setValue(m_previewLineSpacingPercent);
    if (QLineEdit *le = previewLineSpacingSpin->findChild<QLineEdit *>()) {
        le->setReadOnly(true);
        le->setFocusPolicy(Qt::NoFocus);
    }
    connect(previewLineSpacingSpin, &QSpinBox::valueChanged, this, [this](int val) {
        applyPreviewLineSpacing(val);
    });
    previewForm->addRow(tr("Line Spacing:"), previewLineSpacingSpin);

    addLightDarkHeader(previewForm, previewGroup);
    auto applyTableColorsNow = [this]() {
        const ThemeColors &tc = activeColors();
        applyTableColors(tc.tableHeader, tc.tableZebra1, tc.tableZebra2);
    };
    auto applyPreviewBlockBgNow = [this]() {
        const ThemeColors &tc = activeColors();
        applyPreviewBlockBgColors(tc.codeBlockBg, tc.quoteBg);
    };
    addColorPairRow(previewForm, previewGroup, tr("Table Header Color:"), tr("Select Table Header Color"),
        m_lightColors.tableHeader, m_darkColors.tableHeader, applyTableColorsNow);
    addColorPairRow(previewForm, previewGroup, tr("Table Zebra Color 1:"), tr("Select Table Zebra Color 1"),
        m_lightColors.tableZebra1, m_darkColors.tableZebra1, applyTableColorsNow);
    addColorPairRow(previewForm, previewGroup, tr("Table Zebra Color 2:"), tr("Select Table Zebra Color 2"),
        m_lightColors.tableZebra2, m_darkColors.tableZebra2, applyTableColorsNow);
    addColorPairRow(previewForm, previewGroup, tr("Code Block Color:"), tr("Select Code Block Background Color"),
        m_lightColors.codeBlockBg, m_darkColors.codeBlockBg, applyPreviewBlockBgNow);
    addColorPairRow(previewForm, previewGroup, tr("Quote Color:"), tr("Select Quote Background Color"),
        m_lightColors.quoteBg, m_darkColors.quoteBg, applyPreviewBlockBgNow);
    groupsRow->addWidget(previewGroup, 1);

    fontColorLayout->addLayout(groupsRow);

    auto *outputGroup = new QGroupBox(tr("Output"), fontColorPage);
    auto *outputRow = new QHBoxLayout(outputGroup);
    auto *outputFontCombo = new QFontComboBox(outputGroup);
    outputFontCombo->setFontFilters(QFontComboBox::MonospacedFonts);
    if (!m_outputFontFamily.isEmpty())
        outputFontCombo->setCurrentFont(QFont(m_outputFontFamily));
    connect(outputFontCombo, &QFontComboBox::currentFontChanged, this, [this](const QFont &f) {
        applyOutputFont(f.family(), m_outputFontSize);
    });
    outputRow->addWidget(new QLabel(tr("Font:"), outputGroup));
    outputRow->addWidget(outputFontCombo, 1);
    outputRow->addSpacing(12);

    auto *outputFontSizeSpin = new QSpinBox(outputGroup);
    outputFontSizeSpin->setRange(3, 64);
    outputFontSizeSpin->setSingleStep(1);
    outputFontSizeSpin->setSuffix(QStringLiteral(" pt"));
    outputFontSizeSpin->setValue(m_outputFontSize);
    connect(outputFontSizeSpin, &QSpinBox::valueChanged, this, [this](int val) {
        applyOutputFont(m_outputFontFamily, val);
    });
    outputRow->addWidget(new QLabel(tr("Font Size:"), outputGroup));
    outputRow->addWidget(outputFontSizeSpin);
    fontColorLayout->addWidget(outputGroup);
    fontColorLayout->addStretch();
    tabs->addTab(fontColorPage, tr("Font / Color"));

    //	Page 2: Heading
    auto *headingPage = new QWidget(tabs);
    auto *headingLayout = new QVBoxLayout(headingPage);

    auto *titleGroup = new QGroupBox(tr("Title (#)"), headingPage);
    auto *titleRow = new QHBoxLayout(titleGroup);
    auto *h1CenterChk = new QCheckBox(tr("Center"), titleGroup);
    h1CenterChk->setChecked(m_headingStyle.h1Center);
    connect(h1CenterChk, &QCheckBox::toggled, this, [this](bool checked) {
        m_headingStyle.h1Center = checked;
        applyHeadingStyle(m_headingStyle);
    });
    auto *h1ScaleSpin = new QSpinBox(titleGroup);
    h1ScaleSpin->setRange(50, 400);
    h1ScaleSpin->setSingleStep(5);
    h1ScaleSpin->setSuffix(QStringLiteral(" %"));
    h1ScaleSpin->setValue(m_headingStyle.h1ScalePct);
    connect(h1ScaleSpin, &QSpinBox::valueChanged, this, [this](int val) {
        m_headingStyle.h1ScalePct = val;
        applyHeadingStyle(m_headingStyle);
    });
    auto *h1TopSpin = new QSpinBox(titleGroup);
    h1TopSpin->setRange(0, 100);
    h1TopSpin->setSuffix(QStringLiteral(" px"));
    h1TopSpin->setValue(m_headingStyle.h1TopMarginPx);
    connect(h1TopSpin, &QSpinBox::valueChanged, this, [this](int val) {
        m_headingStyle.h1TopMarginPx = val;
        applyHeadingStyle(m_headingStyle);
    });
    auto *h1BottomSpin = new QSpinBox(titleGroup);
    h1BottomSpin->setRange(0, 100);
    h1BottomSpin->setSuffix(QStringLiteral(" px"));
    h1BottomSpin->setValue(m_headingStyle.h1BottomMarginPx);
    connect(h1BottomSpin, &QSpinBox::valueChanged, this, [this](int val) {
        m_headingStyle.h1BottomMarginPx = val;
        applyHeadingStyle(m_headingStyle);
    });
    titleRow->addWidget(h1CenterChk);
    titleRow->addSpacing(16);
    titleRow->addWidget(new QLabel(tr("Size Scale:"), titleGroup));
    titleRow->addWidget(h1ScaleSpin);
    titleRow->addSpacing(16);
    titleRow->addWidget(new QLabel(tr("Top Margin:"), titleGroup));
    titleRow->addWidget(h1TopSpin);
    titleRow->addSpacing(8);
    titleRow->addWidget(new QLabel(tr("Bottom:"), titleGroup));
    titleRow->addWidget(h1BottomSpin);
    titleRow->addStretch();
    headingLayout->addWidget(titleGroup);

    auto *headingStyleGroup = new QGroupBox(tr("Heading Style (## - ######)"), headingPage);
    auto *headingStyleVBox = new QVBoxLayout(headingStyleGroup);
    auto *headingGrid = new QGridLayout();
    headingGrid->setHorizontalSpacing(8);
    headingGrid->setVerticalSpacing(6);

    auto addCenterHeader = [&](const QString &text, int col, int colSpan = 1) {
        auto *lbl = new QLabel(text, headingStyleGroup);
        lbl->setAlignment(Qt::AlignCenter);
        headingGrid->addWidget(lbl, 0, col, 1, colSpan);
    };
    addCenterHeader(tr("Size Scale"), 1);
    addCenterHeader(tr("Bar Width"), 2);
    addCenterHeader(tr("Bar Color (Light / Dark)"), 3, 2);
    addCenterHeader(tr("Top Margin"), 5);
    addCenterHeader(tr("Bottom Margin"), 6);
    addCenterHeader(tr("Separator"), 7);

    const char *kHeadingRowLabels[5] = {
        "## H2", "### H3", "#### H4", "##### H5", "###### H6"
    };

    auto updateBarColorBtn = [](QPushButton *btn, const QColor &col, bool enabled) {
        btn->setEnabled(enabled);
        if (enabled) {
            btn->setText(QString());
            setColorButtonStyle(btn, col);
        } else {
            btn->setText(QStringLiteral("----"));
            btn->setStyleSheet(QStringLiteral("min-width: 60px; height: 22px; color: gray;"));
        }
    };

    struct HeadingRowWidgets {
        QSpinBox *scaleSpin = nullptr;
        QSpinBox *barWidthSpin = nullptr;
        QPushButton *lightBtn = nullptr;
        QPushButton *darkBtn = nullptr;
        QSpinBox *topSpin = nullptr;
        QSpinBox *botSpin = nullptr;
        QCheckBox *sepChk = nullptr;
    };
    HeadingRowWidgets headingRows[5];

    for (int r = 0; r < 5; ++r) {
        const auto &lv = m_headingStyle.levels[r];
        const int row = r + 1;

        auto *lbl = new QLabel(QString::fromLatin1(kHeadingRowLabels[r]), headingStyleGroup);
        headingGrid->addWidget(lbl, row, 0);

        auto *scaleSpin = new QSpinBox(headingStyleGroup);
        scaleSpin->setRange(50, 400);
        scaleSpin->setSingleStep(5);
        scaleSpin->setSuffix(QStringLiteral(" %"));
        scaleSpin->setValue(lv.scalePct);
        connect(scaleSpin, &QSpinBox::valueChanged, this, [this, r](int val) {
            m_headingStyle.levels[r].scalePct = val;
            applyHeadingStyle(m_headingStyle);
        });
        headingGrid->addWidget(scaleSpin, row, 1);

        auto *barWidthSpin = new QSpinBox(headingStyleGroup);
        barWidthSpin->setRange(0, 40);
        barWidthSpin->setSuffix(QStringLiteral(" px"));
        barWidthSpin->setValue(lv.barWidthPx);
        headingGrid->addWidget(barWidthSpin, row, 2);

        auto *lightBtn = new QPushButton(headingStyleGroup);
        auto *darkBtn = new QPushButton(headingStyleGroup);
        updateBarColorBtn(lightBtn, lv.lightBarColor, lv.barWidthPx > 0);
        updateBarColorBtn(darkBtn, lv.darkBarColor, lv.barWidthPx > 0);
        headingGrid->addWidget(lightBtn, row, 3);
        headingGrid->addWidget(darkBtn, row, 4);

        connect(barWidthSpin, &QSpinBox::valueChanged, this, [this, r, lightBtn, darkBtn, updateBarColorBtn](int val) {
            m_headingStyle.levels[r].barWidthPx = val;
            updateBarColorBtn(lightBtn, m_headingStyle.levels[r].lightBarColor, val > 0);
            updateBarColorBtn(darkBtn, m_headingStyle.levels[r].darkBarColor, val > 0);
            applyHeadingStyle(m_headingStyle);
        });
        connect(lightBtn, &QPushButton::clicked, &dlg, [this, &dlg, r, lightBtn, updateBarColorBtn]() {
            const QColor chosen = QColorDialog::getColor(m_headingStyle.levels[r].lightBarColor, &dlg, tr("Bar Color (Light)"));
            if (chosen.isValid()) {
                m_headingStyle.levels[r].lightBarColor = chosen;
                updateBarColorBtn(lightBtn, chosen, m_headingStyle.levels[r].barWidthPx > 0);
                applyHeadingStyle(m_headingStyle);
            }
        });
        connect(darkBtn, &QPushButton::clicked, &dlg, [this, &dlg, r, darkBtn, updateBarColorBtn]() {
            const QColor chosen = QColorDialog::getColor(m_headingStyle.levels[r].darkBarColor, &dlg, tr("Bar Color (Dark)"));
            if (chosen.isValid()) {
                m_headingStyle.levels[r].darkBarColor = chosen;
                updateBarColorBtn(darkBtn, chosen, m_headingStyle.levels[r].barWidthPx > 0);
                applyHeadingStyle(m_headingStyle);
            }
        });

        auto *topSpin = new QSpinBox(headingStyleGroup);
        topSpin->setRange(0, 100);
        topSpin->setSuffix(QStringLiteral(" px"));
        topSpin->setValue(lv.topMarginPx);
        connect(topSpin, &QSpinBox::valueChanged, this, [this, r](int val) {
            m_headingStyle.levels[r].topMarginPx = val;
            applyHeadingStyle(m_headingStyle);
        });
        headingGrid->addWidget(topSpin, row, 5);

        auto *botSpin = new QSpinBox(headingStyleGroup);
        botSpin->setRange(0, 100);
        botSpin->setSuffix(QStringLiteral(" px"));
        botSpin->setValue(lv.bottomMarginPx);
        connect(botSpin, &QSpinBox::valueChanged, this, [this, r](int val) {
            m_headingStyle.levels[r].bottomMarginPx = val;
            applyHeadingStyle(m_headingStyle);
        });
        headingGrid->addWidget(botSpin, row, 6);

        auto *sepWrap = new QWidget(headingStyleGroup);
        auto *sepLay = new QHBoxLayout(sepWrap);
        sepLay->setContentsMargins(0, 0, 0, 0);
        sepLay->setAlignment(Qt::AlignCenter);
        auto *sepChk = new QCheckBox(sepWrap);
        sepChk->setChecked(lv.separator);
        connect(sepChk, &QCheckBox::toggled, this, [this, r](bool checked) {
            m_headingStyle.levels[r].separator = checked;
            applyHeadingStyle(m_headingStyle);
        });
        sepLay->addWidget(sepChk);
        headingGrid->addWidget(sepWrap, row, 7);

        headingRows[r] = { scaleSpin, barWidthSpin, lightBtn, darkBtn, topSpin, botSpin, sepChk };
    }
    headingStyleVBox->addLayout(headingGrid);

    auto *barHintLbl = new QLabel(tr("* Bar Width 0 px hides the bar"), headingStyleGroup);
    barHintLbl->setAlignment(Qt::AlignRight);
    barHintLbl->setStyleSheet(QStringLiteral("color: gray;"));
    headingStyleVBox->addWidget(barHintLbl);

    headingLayout->addWidget(headingStyleGroup);
    headingLayout->addStretch();
    tabs->addTab(headingPage, tr("Heading"));

    //	Page 3: Print / PDF
    auto *printPage = new QWidget(tabs);
    auto *printLayout = new QVBoxLayout(printPage);

    auto *printLayoutGroup = new QGroupBox(tr("Layout"), printPage);
    auto *printLayoutVBox = new QVBoxLayout(printLayoutGroup);

    auto *printPageRow = new QHBoxLayout();
    auto *pageSizeCombo = new QComboBox(printLayoutGroup);
    pageSizeCombo->addItem(tr("Auto (Locale Default)"), -1);
    pageSizeCombo->addItem(QStringLiteral("A4 (210 x 297 mm)"), static_cast<int>(QPageSize::A4));
    pageSizeCombo->addItem(QStringLiteral("A5 (148 x 210 mm)"), static_cast<int>(QPageSize::A5));
    pageSizeCombo->addItem(QStringLiteral("A3 (297 x 420 mm)"), static_cast<int>(QPageSize::A3));
    pageSizeCombo->addItem(QStringLiteral("B5 (JIS, 182 x 257 mm)"), static_cast<int>(QPageSize::JisB5));
    pageSizeCombo->addItem(QStringLiteral("B4 (JIS, 257 x 364 mm)"), static_cast<int>(QPageSize::JisB4));
    pageSizeCombo->addItem(QStringLiteral("Letter (8.5 x 11 in)"), static_cast<int>(QPageSize::Letter));
    pageSizeCombo->addItem(QStringLiteral("Legal (8.5 x 14 in)"), static_cast<int>(QPageSize::Legal));
    {
        const int psIdx = pageSizeCombo->findData(m_printPageSizeId);
        pageSizeCombo->setCurrentIndex(psIdx >= 0 ? psIdx : 0);
    }

    auto *orientationCombo = new QComboBox(printLayoutGroup);
    orientationCombo->addItem(tr("Portrait"), false);
    orientationCombo->addItem(tr("Landscape"), true);
    orientationCombo->setCurrentIndex(m_printLandscape ? 1 : 0);

    auto *columnsSpin = new QSpinBox(printLayoutGroup);
    columnsSpin->setRange(1, 4);
    columnsSpin->setSingleStep(1);
    columnsSpin->setValue(qBound(1, m_printColumns, 4));

    printPageRow->addWidget(new QLabel(tr("Page Size:"), printLayoutGroup));
    printPageRow->addWidget(pageSizeCombo);
    printPageRow->addSpacing(12);
    printPageRow->addWidget(new QLabel(tr("Orientation:"), printLayoutGroup));
    printPageRow->addWidget(orientationCombo);
    printPageRow->addSpacing(12);
    printPageRow->addWidget(new QLabel(tr("Columns:"), printLayoutGroup));
    printPageRow->addWidget(columnsSpin);
    printPageRow->addStretch();
    printLayoutVBox->addLayout(printPageRow);

    auto *printMarginRow = new QHBoxLayout();
    auto makeMarginSpin = [&](int val) {
        auto *sb = new QSpinBox(printLayoutGroup);
        sb->setRange(0, 100);
        sb->setSingleStep(1);
        sb->setSuffix(QStringLiteral(" mm"));
        sb->setValue(val);
        return sb;
    };
    auto *marginTopSpin = makeMarginSpin(m_printMarginTopMm);
    auto *marginBottomSpin = makeMarginSpin(m_printMarginBottomMm);
    auto *marginLeftSpin = makeMarginSpin(m_printMarginLeftMm);
    auto *marginRightSpin = makeMarginSpin(m_printMarginRightMm);
    printMarginRow->addWidget(new QLabel(tr("Margins:"), printLayoutGroup));
    printMarginRow->addWidget(new QLabel(tr("Top"), printLayoutGroup));
    printMarginRow->addWidget(marginTopSpin);
    printMarginRow->addWidget(new QLabel(tr("Bottom"), printLayoutGroup));
    printMarginRow->addWidget(marginBottomSpin);
    printMarginRow->addWidget(new QLabel(tr("Left"), printLayoutGroup));
    printMarginRow->addWidget(marginLeftSpin);
    printMarginRow->addWidget(new QLabel(tr("Right"), printLayoutGroup));
    printMarginRow->addWidget(marginRightSpin);
    printMarginRow->addStretch();
    printLayoutVBox->addLayout(printMarginRow);

    auto *printTypographyRow = new QHBoxLayout();
    auto *justifyBodyChk = new QCheckBox(tr("Justify Body"), printLayoutGroup);
    justifyBodyChk->setChecked(m_justifyBody);
    auto *hangingPunctChk = new QCheckBox(tr("Hanging Punctuation"), printLayoutGroup);
    hangingPunctChk->setChecked(m_hangingPunctuation);
    auto *lineEndHalfChk = new QCheckBox(tr("Line-End Punct. Half-Width"), printLayoutGroup);
    lineEndHalfChk->setChecked(m_lineEndHalfWidth);
    printTypographyRow->addWidget(justifyBodyChk);
    printTypographyRow->addSpacing(12);
    printTypographyRow->addWidget(hangingPunctChk);
    printTypographyRow->addSpacing(12);
    printTypographyRow->addWidget(lineEndHalfChk);
    printTypographyRow->addStretch();
    printLayoutVBox->addLayout(printTypographyRow);

    auto *printJaEnRow = new QHBoxLayout();
    auto *jaEnSpacingCombo = new QComboBox(printLayoutGroup);
    jaEnSpacingCombo->addItem(tr("Off"), 0);
    jaEnSpacingCombo->addItem(tr("1/2 em (Half)"), 2);
    jaEnSpacingCombo->addItem(tr("1/3 em (Third)"), 3);
    jaEnSpacingCombo->addItem(tr("1/4 em (Quarter)"), 4);
    {
        const int idx = jaEnSpacingCombo->findData(m_jaEnSpacingDiv);
        jaEnSpacingCombo->setCurrentIndex(idx >= 0 ? idx : 3);
    }
    printJaEnRow->addWidget(new QLabel(tr("Ja-En Spacing:"), printLayoutGroup));
    printJaEnRow->addWidget(jaEnSpacingCombo);
    printJaEnRow->addSpacing(16);
    auto *knuthPlassChk = new QCheckBox(tr("Optimal Paragraph Line Breaking (Knuth-Plass)"), printLayoutGroup);
    knuthPlassChk->setChecked(m_knuthPlassEnabled);
    printJaEnRow->addWidget(knuthPlassChk);
    printJaEnRow->addStretch();
    printLayoutVBox->addLayout(printJaEnRow);

    printLayout->addWidget(printLayoutGroup);

    auto *hfGroup = new QGroupBox(tr("Header / Footer"), printPage);
    auto *hfLayout = new QVBoxLayout(hfGroup);

    auto *presetRow = new QHBoxLayout();
    presetRow->addWidget(new QLabel(tr("Preset:"), hfGroup));
    auto *presetCombo = new QComboBox(hfGroup);
    presetCombo->addItem(tr("(Custom)"));
    presetCombo->addItem(tr("None"));
    presetCombo->addItem(tr("Simple (Footer: Page Number)"));
    presetCombo->addItem(tr("Business (Header: Title & Date / Footer: Page)"));
    presetCombo->addItem(tr("Technical (Header: Filename & Date / Footer: Confidential & Page)"));
    presetRow->addWidget(presetCombo, 1);
    hfLayout->addLayout(presetRow);

    const QStringList hfCandidates = {
        QString(),
        QStringLiteral("{title}"),
        QStringLiteral("{filename}"),
        QStringLiteral("{date}"),
        QStringLiteral("{time}"),
        QStringLiteral("{page}"),
        QStringLiteral("{page} / {pages}"),
        QStringLiteral("- {page} / {pages} -"),
    };
    auto makeHfCombo = [&](const QString &initial) {
        auto *cb = new QComboBox(hfGroup);
        cb->setEditable(true);
        cb->addItems(hfCandidates);
        cb->setCurrentText(initial);
        if (QLineEdit *le = cb->lineEdit())
            le->setPlaceholderText(tr("(none)"));
        return cb;
    };

    auto *headerChkRow = new QHBoxLayout();
    auto *showHeaderChk = new QCheckBox(tr("Show Header"), hfGroup);
    showHeaderChk->setChecked(m_printHF.showHeader);
    auto *headerLineChk = new QCheckBox(tr("Separator Line"), hfGroup);
    headerLineChk->setChecked(m_printHF.headerLine);
    headerChkRow->addWidget(showHeaderChk);
    headerChkRow->addSpacing(16);
    headerChkRow->addWidget(headerLineChk);
    headerChkRow->addStretch();
    hfLayout->addLayout(headerChkRow);

    auto *headerCols = new QGridLayout();
    auto *hlLbl = new QLabel(tr("Left"), hfGroup);
    auto *hcLbl = new QLabel(tr("Center"), hfGroup);
    auto *hrLbl = new QLabel(tr("Right"), hfGroup);
    hlLbl->setAlignment(Qt::AlignCenter);
    hcLbl->setAlignment(Qt::AlignCenter);
    hrLbl->setAlignment(Qt::AlignCenter);
    auto *headerLeftCB = makeHfCombo(m_printHF.headerLeft);
    auto *headerCenterCB = makeHfCombo(m_printHF.headerCenter);
    auto *headerRightCB = makeHfCombo(m_printHF.headerRight);
    headerCols->addWidget(hlLbl, 0, 0);
    headerCols->addWidget(hcLbl, 0, 1);
    headerCols->addWidget(hrLbl, 0, 2);
    headerCols->addWidget(headerLeftCB, 1, 0);
    headerCols->addWidget(headerCenterCB, 1, 1);
    headerCols->addWidget(headerRightCB, 1, 2);
    hfLayout->addLayout(headerCols);

    auto *footerChkRow = new QHBoxLayout();
    auto *showFooterChk = new QCheckBox(tr("Show Footer"), hfGroup);
    showFooterChk->setChecked(m_printHF.showFooter);
    auto *footerLineChk = new QCheckBox(tr("Separator Line"), hfGroup);
    footerLineChk->setChecked(m_printHF.footerLine);
    footerChkRow->addWidget(showFooterChk);
    footerChkRow->addSpacing(16);
    footerChkRow->addWidget(footerLineChk);
    footerChkRow->addStretch();
    hfLayout->addLayout(footerChkRow);

    auto *footerCols = new QGridLayout();
    auto *flLbl = new QLabel(tr("Left"), hfGroup);
    auto *fcLbl = new QLabel(tr("Center"), hfGroup);
    auto *frLbl = new QLabel(tr("Right"), hfGroup);
    flLbl->setAlignment(Qt::AlignCenter);
    fcLbl->setAlignment(Qt::AlignCenter);
    frLbl->setAlignment(Qt::AlignCenter);
    auto *footerLeftCB = makeHfCombo(m_printHF.footerLeft);
    auto *footerCenterCB = makeHfCombo(m_printHF.footerCenter);
    auto *footerRightCB = makeHfCombo(m_printHF.footerRight);
    footerCols->addWidget(flLbl, 0, 0);
    footerCols->addWidget(fcLbl, 0, 1);
    footerCols->addWidget(frLbl, 0, 2);
    footerCols->addWidget(footerLeftCB, 1, 0);
    footerCols->addWidget(footerCenterCB, 1, 1);
    footerCols->addWidget(footerRightCB, 1, 2);
    hfLayout->addLayout(footerCols);

    auto syncHeaderEnabled = [showHeaderChk, headerLineChk, headerLeftCB, headerCenterCB, headerRightCB]() {
        const bool on = showHeaderChk->isChecked();
        headerLineChk->setEnabled(on);
        headerLeftCB->setEnabled(on);
        headerCenterCB->setEnabled(on);
        headerRightCB->setEnabled(on);
    };
    auto syncFooterEnabled = [showFooterChk, footerLineChk, footerLeftCB, footerCenterCB, footerRightCB]() {
        const bool on = showFooterChk->isChecked();
        footerLineChk->setEnabled(on);
        footerLeftCB->setEnabled(on);
        footerCenterCB->setEnabled(on);
        footerRightCB->setEnabled(on);
    };
    syncHeaderEnabled();
    syncFooterEnabled();
    connect(showHeaderChk, &QCheckBox::toggled, &dlg, [syncHeaderEnabled](bool) { syncHeaderEnabled(); });
    connect(showFooterChk, &QCheckBox::toggled, &dlg, [syncFooterEnabled](bool) { syncFooterEnabled(); });

    auto *skipFirstChk = new QCheckBox(tr("Do not show header/footer on first page (for cover page)"), hfGroup);
    skipFirstChk->setChecked(m_printHF.skipFirstPage);
    hfLayout->addWidget(skipFirstChk);

    auto *varHintLbl = new QLabel(
        tr("Variables: {page} Page  {pages} Total Pages  {title} Title/H1  {filename} Filename  {date} Date  {time} Time"),
        hfGroup);
    varHintLbl->setWordWrap(true);
    varHintLbl->setStyleSheet(QStringLiteral("color: gray;"));
    hfLayout->addWidget(varHintLbl);

    connect(presetCombo, &QComboBox::currentIndexChanged, &dlg,
        [showHeaderChk, headerLineChk, headerLeftCB, headerCenterCB, headerRightCB,
         showFooterChk, footerLineChk, footerLeftCB, footerCenterCB, footerRightCB](int idx) {
            if (idx == 1) { // None
                showHeaderChk->setChecked(false);
                showFooterChk->setChecked(false);
            } else if (idx == 2) { // Simple
                showHeaderChk->setChecked(false);
                showFooterChk->setChecked(true);
                footerLineChk->setChecked(false);
                footerLeftCB->setCurrentText(QString());
                footerCenterCB->setCurrentText(QStringLiteral("- {page} / {pages} -"));
                footerRightCB->setCurrentText(QString());
            } else if (idx == 3) { // Business
                showHeaderChk->setChecked(true);
                headerLineChk->setChecked(true);
                headerLeftCB->setCurrentText(QStringLiteral("{title}"));
                headerCenterCB->setCurrentText(QString());
                headerRightCB->setCurrentText(QStringLiteral("{date}"));
                showFooterChk->setChecked(true);
                footerLineChk->setChecked(false);
                footerLeftCB->setCurrentText(QString());
                footerCenterCB->setCurrentText(QStringLiteral("- {page} / {pages} -"));
                footerRightCB->setCurrentText(QString());
            } else if (idx == 4) { // Technical
                showHeaderChk->setChecked(true);
                headerLineChk->setChecked(true);
                headerLeftCB->setCurrentText(QStringLiteral("{filename}"));
                headerCenterCB->setCurrentText(QString());
                headerRightCB->setCurrentText(QStringLiteral("{date}"));
                showFooterChk->setChecked(true);
                footerLineChk->setChecked(true);
                footerLeftCB->setCurrentText(QStringLiteral("Confidential"));
                footerCenterCB->setCurrentText(QString());
                footerRightCB->setCurrentText(QStringLiteral("{page} / {pages}"));
            }
        });

    printLayout->addWidget(hfGroup);
    printLayout->addStretch();
    tabs->addTab(printPage, tr("Print / PDF"));

    const int startTab = (initialTab >= 0)
        ? initialTab
        : QSettings().value(KEY_SETTINGS_LAST_TAB, 0).toInt();
    tabs->setCurrentIndex(qBound(0, startTab, tabs->count() - 1));
    layout->addWidget(tabs, 1);

    auto *bottomRow = new QHBoxLayout();
    auto *resetColorsBtn = new QPushButton(tr("Reset Colors"), &dlg);
    connect(resetColorsBtn, &QPushButton::clicked, &dlg, [this, colorPairs]() {
        if (isSystemDarkMode()) {
            m_darkColors = ThemeColors::defaultDark();
            for (const ColorPairEntry &e : colorPairs)
                setColorButtonStyle(e.darkBtn, *e.darkColor);
        } else {
            m_lightColors = ThemeColors::defaultLight();
            for (const ColorPairEntry &e : colorPairs)
                setColorButtonStyle(e.lightBtn, *e.lightColor);
        }
        applyActiveThemeColors();
    });
    auto *resetHeadingBtn = new QPushButton(tr("Reset Heading Settings"), &dlg);
    connect(resetHeadingBtn, &QPushButton::clicked, &dlg, [this, h1CenterChk, h1ScaleSpin, h1TopSpin, h1BottomSpin, headingRows, updateBarColorBtn]() {
        m_headingStyle = MarkdownPreview::HeadingStyle::defaults();
        {
            const QSignalBlocker b1(h1CenterChk), b2(h1ScaleSpin), b3(h1TopSpin), b4(h1BottomSpin);
            h1CenterChk->setChecked(m_headingStyle.h1Center);
            h1ScaleSpin->setValue(m_headingStyle.h1ScalePct);
            h1TopSpin->setValue(m_headingStyle.h1TopMarginPx);
            h1BottomSpin->setValue(m_headingStyle.h1BottomMarginPx);
        }
        for (int r = 0; r < 5; ++r) {
            const auto &lv = m_headingStyle.levels[r];
            const auto &w = headingRows[r];
            const QSignalBlocker bs(w.scaleSpin), bw(w.barWidthSpin), bt(w.topSpin), bb(w.botSpin), bp(w.sepChk);
            w.scaleSpin->setValue(lv.scalePct);
            w.barWidthSpin->setValue(lv.barWidthPx);
            updateBarColorBtn(w.lightBtn, lv.lightBarColor, lv.barWidthPx > 0);
            updateBarColorBtn(w.darkBtn, lv.darkBarColor, lv.barWidthPx > 0);
            w.topSpin->setValue(lv.topMarginPx);
            w.botSpin->setValue(lv.bottomMarginPx);
            w.sepChk->setChecked(lv.separator);
        }
        applyHeadingStyle(m_headingStyle);
    });
    auto syncResetButtons = [tabs, resetColorsBtn, resetHeadingBtn]() {
        const int idx = tabs->currentIndex();
        resetColorsBtn->setVisible(idx == 1);
        resetHeadingBtn->setVisible(idx == 2);
    };
    syncResetButtons();
    connect(tabs, &QTabWidget::currentChanged, &dlg, [syncResetButtons](int) { syncResetButtons(); });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    bottomRow->addWidget(resetColorsBtn);
    bottomRow->addWidget(resetHeadingBtn);
    bottomRow->addStretch();
    bottomRow->addWidget(buttons);
    layout->addLayout(bottomRow);

    const int execRes = dlg.exec();
    QSettings().setValue(KEY_SETTINGS_LAST_TAB, tabs->currentIndex());
    if (execRes == QDialog::Accepted) {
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
        m_autoSvgCompleter = autoSvgCmplChk->isChecked();
        m_printMarginLeftMm = marginLeftSpin->value();
        m_printMarginRightMm = marginRightSpin->value();
        m_printMarginTopMm = marginTopSpin->value();
        m_printMarginBottomMm = marginBottomSpin->value();
        m_printPageSizeId = pageSizeCombo->currentData().toInt();
        m_printLandscape = orientationCombo->currentData().toBool();
        m_printColumns = qBound(1, columnsSpin->value(), 4);
        m_justifyBody = justifyBodyChk->isChecked();
        m_hangingPunctuation = hangingPunctChk->isChecked();
        m_lineEndHalfWidth = lineEndHalfChk->isChecked();
        m_knuthPlassEnabled = knuthPlassChk->isChecked();
        {
            const int rawDiv = jaEnSpacingCombo->currentData().toInt();
            m_jaEnSpacingDiv = (rawDiv <= 0) ? 0 : qBound(2, rawDiv, 4);
        }
        m_printHF.showHeader = showHeaderChk->isChecked();
        m_printHF.headerLine = headerLineChk->isChecked();
        m_printHF.headerLeft = headerLeftCB->currentText();
        m_printHF.headerCenter = headerCenterCB->currentText();
        m_printHF.headerRight = headerRightCB->currentText();
        m_printHF.showFooter = showFooterChk->isChecked();
        m_printHF.footerLine = footerLineChk->isChecked();
        m_printHF.footerLeft = footerLeftCB->currentText();
        m_printHF.footerCenter = footerCenterCB->currentText();
        m_printHF.footerRight = footerRightCB->currentText();
        m_printHF.skipFirstPage = skipFirstChk->isChecked();
        applyPrintHeaderFooter();
        if (m_tabWidget) {
            for (int i = 0; i < m_tabWidget->count(); ++i) {
                if (TextEdit *ed = textEditAt(i))
                    ed->setAutoSvgCompleter(m_autoSvgCompleter);
                if (auto *sp = qobject_cast<QSplitter *>(m_tabWidget->widget(i))) {
                    if (auto *pv = dynamic_cast<MarkdownPreviewQ *>(sp->widget(1))) {
                        pv->setPrintMarginsMm(m_printMarginLeftMm, m_printMarginRightMm, m_printMarginTopMm, m_printMarginBottomMm);
                        pv->setPrintPageFormat(m_printPageSizeId, m_printLandscape);
                    }
                    if (sp->count() >= 6) {
                        if (auto *rich = dynamic_cast<MarkdownPreview *>(sp->widget(5))) {
                            rich->setPrintMarginsMm(m_printMarginLeftMm, m_printMarginRightMm, m_printMarginTopMm, m_printMarginBottomMm);
                            rich->setPrintPageFormat(m_printPageSizeId, m_printLandscape);
                            rich->setPrintColumns(m_printColumns);
                            rich->setJustifyBody(m_justifyBody);
                            rich->setJaEnSpacingDiv(m_jaEnSpacingDiv);
                            rich->setHangingPunctuation(m_hangingPunctuation);
                            rich->setLineEndHalfWidth(m_lineEndHalfWidth);
                            rich->setKnuthPlassEnabled(m_knuthPlassEnabled);
                        }
                    }
                }
            }
        }
        applyEditorFont(fontCombo->currentFont().family(), fontSizeSpin->value());
        applyPreviewFont(previewFontCombo->currentFont().family(), previewFontSizeSpin->value());
        applyPreviewLineSpacing(previewLineSpacingSpin->value());
        applyOutputFont(outputFontCombo->currentFont().family(), outputFontSizeSpin->value());
        applyLineSpacing(lineSpacingSpin->value());
        QSettings settings;
        settings.setValue(KEY_EDITOR_FONT_FAMILY, m_editorFontFamily);
        settings.setValue(KEY_AUTO_SVG_CMPL, m_autoSvgCompleter);
        settings.setValue(KEY_PRINT_MARGIN_LEFT, m_printMarginLeftMm);
        settings.setValue(KEY_PRINT_MARGIN_RIGHT, m_printMarginRightMm);
        settings.setValue(KEY_PRINT_MARGIN_TOP, m_printMarginTopMm);
        settings.setValue(KEY_PRINT_MARGIN_BOTTOM, m_printMarginBottomMm);
        settings.setValue(KEY_PRINT_PAGE_SIZE, m_printPageSizeId);
        settings.setValue(KEY_PRINT_LANDSCAPE, m_printLandscape);
        settings.setValue(KEY_PRINT_COLUMNS, m_printColumns);
        settings.setValue(KEY_PRINT_JUSTIFY_BODY, m_justifyBody);
        settings.setValue(KEY_PRINT_JA_EN_SPACING_DIV, m_jaEnSpacingDiv);
        settings.setValue(KEY_PRINT_HANGING_PUNCT, m_hangingPunctuation);
        settings.setValue(KEY_PRINT_LINE_END_HALF_WIDTH, m_lineEndHalfWidth);
        settings.setValue(KEY_PRINT_KNUTH_PLASS, m_knuthPlassEnabled);
        settings.setValue(KEY_PRINT_HF_SHOW_HEADER, m_printHF.showHeader);
        settings.setValue(KEY_PRINT_HF_HEADER_LINE, m_printHF.headerLine);
        settings.setValue(KEY_PRINT_HF_HEADER_LEFT, m_printHF.headerLeft);
        settings.setValue(KEY_PRINT_HF_HEADER_CENTER, m_printHF.headerCenter);
        settings.setValue(KEY_PRINT_HF_HEADER_RIGHT, m_printHF.headerRight);
        settings.setValue(KEY_PRINT_HF_SHOW_FOOTER, m_printHF.showFooter);
        settings.setValue(KEY_PRINT_HF_FOOTER_LINE, m_printHF.footerLine);
        settings.setValue(KEY_PRINT_HF_FOOTER_LEFT, m_printHF.footerLeft);
        settings.setValue(KEY_PRINT_HF_FOOTER_CENTER, m_printHF.footerCenter);
        settings.setValue(KEY_PRINT_HF_FOOTER_RIGHT, m_printHF.footerRight);
        settings.setValue(KEY_PRINT_HF_SKIP_FIRST, m_printHF.skipFirstPage);
        settings.setValue(KEY_EDITOR_FONT_SIZE, m_editorFontSize);
        settings.setValue(KEY_PREVIEW_FONT_FAMILY, m_previewFontFamily);
        settings.setValue(KEY_PREVIEW_FONT_SIZE, m_previewFontSize);
        settings.setValue(KEY_PREVIEW_LINE_SPACING_PERCENT, m_previewLineSpacingPercent);
        settings.setValue(KEY_LINE_SPACING_PERCENT, m_lineSpacingPercent);
        settings.setValue(KEY_HEADING_COLOR, m_lightColors.heading);
        settings.setValue(KEY_EMPHASIS_COLOR, m_lightColors.emphasis);
        settings.setValue(KEY_SEARCH_MATCH_COLOR, m_lightColors.searchMatch);
        settings.setValue(KEY_CONTROL_MARK_COLOR, m_lightColors.controlMark);
        settings.setValue(KEY_LINENUM_BG_COLOR, m_lightColors.lineNumBg);
        settings.setValue(KEY_SAVED_LINE_COLOR, m_lightColors.savedLine);
        settings.setValue(KEY_MODIFIED_LINE_COLOR, m_lightColors.modifiedLine);
        settings.setValue(KEY_TABLE_HEADER_COLOR, m_lightColors.tableHeader);
        settings.setValue(KEY_TABLE_ZEBRA_COLOR1, m_lightColors.tableZebra1);
        settings.setValue(KEY_TABLE_ZEBRA_COLOR2, m_lightColors.tableZebra2);
        settings.setValue(KEY_CODE_BLOCK_BG_COLOR, m_lightColors.codeBlockBg);
        settings.setValue(KEY_QUOTE_BG_COLOR, m_lightColors.quoteBg);

        settings.setValue(KEY_DARK_HEADING_COLOR, m_darkColors.heading);
        settings.setValue(KEY_DARK_EMPHASIS_COLOR, m_darkColors.emphasis);
        settings.setValue(KEY_DARK_SEARCH_MATCH_COLOR, m_darkColors.searchMatch);
        settings.setValue(KEY_DARK_CONTROL_MARK_COLOR, m_darkColors.controlMark);
        settings.setValue(KEY_DARK_LINENUM_BG_COLOR, m_darkColors.lineNumBg);
        settings.setValue(KEY_DARK_SAVED_LINE_COLOR, m_darkColors.savedLine);
        settings.setValue(KEY_DARK_MODIFIED_LINE_COLOR, m_darkColors.modifiedLine);
        settings.setValue(KEY_DARK_TABLE_HEADER_COLOR, m_darkColors.tableHeader);
        settings.setValue(KEY_DARK_TABLE_ZEBRA_COLOR1, m_darkColors.tableZebra1);
        settings.setValue(KEY_DARK_TABLE_ZEBRA_COLOR2, m_darkColors.tableZebra2);
        settings.setValue(KEY_DARK_CODE_BLOCK_BG_COLOR, m_darkColors.codeBlockBg);
        settings.setValue(KEY_DARK_QUOTE_BG_COLOR, m_darkColors.quoteBg);

        settings.setValue(KEY_OUTPUT_FONT_FAMILY, m_outputFontFamily);
        settings.setValue(KEY_OUTPUT_FONT_SIZE, m_outputFontSize);
        saveHeadingStyle(settings, m_headingStyle);
    } else {
        applyEditorFont(origFontFamily, origFontSize);
        applyPreviewFont(origPreviewFontFamily, origPreviewFontSize);
        applyPreviewLineSpacing(origPreviewLineSpacingPercent);
        m_printHF = origPrintHF;
        applyPrintHeaderFooter();
        applyOutputFont(origOutputFontFamily, origOutputFontSize);
        applyLineSpacing(origPercent);
        m_lightColors = origLightColors;
        m_darkColors = origDarkColors;
        m_headingStyle = origHeadingStyle;
        applyActiveThemeColors();
    }
}

void MainWindow::onClipboardDataChanged()
{
    QClipboard *cb = QApplication::clipboard();
    if (!cb)
        return;
    const QString text = cb->text();
    constexpr qsizetype kMaxClipboardEntryChars = 65536;
    if (text.isEmpty() || text.size() > kMaxClipboardEntryChars)
        return;
    if (!m_clipboardHist.isEmpty() && m_clipboardHist.first() == text)
        return;
    m_clipboardHist.removeAll(text);
    m_clipboardHist.push_front(text);
    while (m_clipboardHist.size() > 50)
        m_clipboardHist.pop_back();

    QStringList toSave;
    toSave.reserve(m_clipboardHist.size());
    for (const QString &s : m_clipboardHist) {
        if (s.size() <= 65536)
            toSave.append(s);
    }
    QSettings settings;
    settings.setValue(KEY_CLIPBOARD_HISTORY, toSave);
}

void MainWindow::onClipboardHistory()
{
    onClipboardDataChanged();
    QPointer<QWidget> prevFocus = QApplication::focusWidget();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Clipboard History"));
    dlg.resize(520, 320);
    auto *layout = new QVBoxLayout(&dlg);

    auto *list = new QListWidget(&dlg);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (const QString &s : m_clipboardHist) {
        QString display = s;
        display.replace(QStringLiteral("\r\n"), QStringLiteral(" \u21B5 "));
        display.replace(QChar('\r'), QStringLiteral(" \u21B5 "));
        display.replace(QChar('\n'), QStringLiteral(" \u21B5 "));
        if (display.size() > 200)
            display = display.left(200) + QStringLiteral("...");
        auto *item = new QListWidgetItem(display, list);
        item->setData(Qt::UserRole, s);
        item->setToolTip(s.size() > 1000 ? (s.left(1000) + QStringLiteral("...")) : s);
    }
    if (list->count() > 0)
        list->setCurrentRow(0);
    layout->addWidget(list, 1);

    auto *btnRow = new QHBoxLayout();
    auto *btnInsert = new QPushButton(tr("Insert at Cursor"), &dlg);
    auto *btnUpdateCB = new QPushButton(tr("&Update Clipboard"), &dlg);
    auto *btnCancel = new QPushButton(tr("Cancel"), &dlg);
    btnInsert->setDefault(true);
    btnInsert->setEnabled(list->count() > 0);
    btnUpdateCB->setEnabled(list->count() > 0);
    btnRow->addStretch();
    btnRow->addWidget(btnInsert);
    btnRow->addWidget(btnUpdateCB);
    btnRow->addWidget(btnCancel);
    btnRow->addStretch();
    layout->addLayout(btnRow);

    enum class Action { Cancel, Insert, UpdateClipboard };
    Action chosenAction = Action::Cancel;

    connect(btnInsert, &QPushButton::clicked, &dlg, [&]() {
        chosenAction = Action::Insert;
        dlg.accept();
    });
    connect(list, &QListWidget::itemDoubleClicked, &dlg, [&](QListWidgetItem *) {
        chosenAction = Action::Insert;
        dlg.accept();
    });
    connect(btnUpdateCB, &QPushButton::clicked, &dlg, [&]() {
        chosenAction = Action::UpdateClipboard;
        dlg.accept();
    });
    connect(btnCancel, &QPushButton::clicked, &dlg, &QDialog::reject);

    list->setFocus();
    if (dlg.exec() != QDialog::Accepted)
        return;

    QListWidgetItem *curItem = list->currentItem();
    if (!curItem)
        return;
    QString text = curItem->data(Qt::UserRole).toString();
    if (text.isEmpty())
        return;

    if (chosenAction == Action::UpdateClipboard) {
        if (QClipboard *cb = QApplication::clipboard())
            cb->setText(text);
        statusBar()->showMessage(tr("Clipboard updated."), 3000);
        return;
    }

    if (chosenAction == Action::Insert) {
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        text.replace(QChar('\r'), QChar('\n'));
        if (auto *le = qobject_cast<QLineEdit *>(prevFocus.data())) {
            le->insert(text);
            le->setFocus();
            return;
        }
        if (TextEdit *edit = activeTextEdit()) {
            const TextCursor c = edit->textCursor();
            const int s = static_cast<int>(c.hasSelection() ? c.selectionStart() : c.position());
            const int e = static_cast<int>(c.hasSelection() ? c.selectionEnd() : c.position());
            edit->applyPreviewEdit(s, e, text);
            edit->setFocus();
        }
    }
}

void MainWindow::onAction_MarkdownCheatSheet()
{
    const int lang = QSettings().value(KEY_LANGUAGE, SystemDefault).toInt();
    const bool isJapanese = (lang == Japanese)
        || (lang == SystemDefault && QLocale::system().language() == QLocale::Japanese);
    do_output(isJapanese ? QStringLiteral(R"(
マークダウン書式：
# タイトル
## 大見出し
### 中見出し
本文...
**ボールド** *イタリック* ~~打ち消し線~~ `code`
脚注: 本文^[脚注テキスト]（通し番号 *1, *2... で自動採番）
Pandoc スパン: [強調]{style="color: #cc0000; background-color: #fff3a0;"} / [テキスト]{.class #id}
スタイル定義:
:::style
  .warn { color: #cc0000; font-weight: bold; }
  #lead { background-color: #fff3a0; font-size: 14pt; }
:::
[注意]{.warn} / <div id="lead">本文</div>
1. 連番
- リスト
- [ ] チェックボックス
> 引用
リンク: [テキスト](url) or [テキスト](filename.md#見出し)
画像: ![テキスト](image.png) or 画像ペースト
表組み:（Table: 行と {header=N width=...} は省略可）
Table: title-text
|見出し|見出し|
|-----:|------|
|   123|abc   |

Table: title-text
```CSV{header=1 width=50%}
見出し, 見出し
123, abc
```
```SVG
<svg width="320" height="200">
  <ellipse cx="160" cy="100" rx="100" ry="50" fill="yellow" stroke="green" stroke-width="2"/>
  <text x="160" y="100" font-family="Arial" font-size="24" text-anchor="middle" dominant-baseline="central" >
    Hello SVG!
  </text>
</svg>
```
```keisen
┌────┐    ┌────┐
│  入力  │─→│  出力  │
└────┘    └────┘
```
罫線モード: Shift + F5
　罫線描画: Ctrl + 上下左右キー
　罫線消去: Ctrl + Shift + 上下左右キー
)") : QStringLiteral(R"(
Markdown syntax:
# Title
## Heading 1
### Heading 2
Body text...
**Bold** *Italic* ~~Strikethrough~~ `code`
Footnote: text^[footnote text] (auto-numbered *1, *2...)
Pandoc span: [text]{style="color: #cc0000; background-color: #fff3a0;"} / [text]{.class #id}
Style definition:
:::style
  .warn { color: #cc0000; font-weight: bold; }
  #lead { background-color: #fff3a0; font-size: 14pt; }
:::
[Warning]{.warn} / <div id="lead">Body</div>
1. Numbered list
- Bullet list
- [ ] Checkbox
> Blockquote
Link: [Text](url) or [Text](filename.md#heading)
Image: ![Text](image.png) or Paste image
Table: (Table: line and {header=N width=...} are optional)
Table: title-text
|Header|Header|
|-----:|------|
|   123|abc   |

Table: title-text
```CSV{header=1 width=50%}
Header, Header
123, abc
```
```SVG
<svg width="320" height="200">
  <ellipse cx="160" cy="100" rx="100" ry="50" fill="yellow" stroke="green" stroke-width="2"/>
  <text x="160" y="100" font-family="Arial" font-size="24" text-anchor="middle" dominant-baseline="central" >
    Hello SVG!
  </text>
</svg>
```
```keisen
┌────┐    ┌────┐
│ Input  │─→│ Output │
└────┘    └────┘
```
Keisen mode: Shift + F5
　Draw: Ctrl + Arrow keys
　Erase: Ctrl + Shift + Arrow keys
)"));
}

void MainWindow::onAction_ViCheatSheet()
{
    do_output(ViEngine::cheatSheet());
}

void MainWindow::onAction_MindMapCheatSheet()
{
    const int lang = QSettings().value(KEY_LANGUAGE, SystemDefault).toInt();
    const bool isJapanese = (lang == Japanese)
        || (lang == SystemDefault && QLocale::system().language() == QLocale::Japanese);
    do_output(MindMapView::cheatSheet(isJapanese));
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
    if (TextEdit *edit = currentTextEdit()) {
        if (m_viKeybind)
            syncKeisenActionsFromVi(edit->viEngine()->mode() == ViMode::Keisen, edit->viEngine()->isKeisenThick());
        edit->setFocus();
    }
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

static QString buildDefaultSavePath(TextDocument *doc, const QString &baseDir)
{
    const QString dir = baseDir.isEmpty() ? QDir::currentPath() : baseDir;
    if (!doc)
        return dir;
    const int nLines = doc->lineMgr().lineCount();
    QString candidate;
    bool inCode = false;
    for (int ln = 0; ln < nLines; ++ln) {
        QString line = doc->findBlockByNumber(ln).text();
        if (line.endsWith(QChar('\n'))) line.chop(1);
        if (line.endsWith(QChar('\r'))) line.chop(1);
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("```"))) {
            inCode = !inCode;
            continue;
        }
        if (inCode)
            continue;
        if (trimmed.startsWith(QStringLiteral("# ")) || trimmed.startsWith(QStringLiteral("#\t"))) {
            const QString title = trimmed.mid(1).trimmed();
            if (!title.isEmpty()) {
                candidate = title;
                break;
            }
        }
    }
    if (candidate.isEmpty() && nLines > 0) {
        QString line0 = doc->findBlockByNumber(0).text();
        if (line0.endsWith(QChar('\n'))) line0.chop(1);
        if (line0.endsWith(QChar('\r'))) line0.chop(1);
        candidate = line0.trimmed();
    }
    QString sanitized;
    sanitized.reserve(candidate.size());
    for (const QChar ch : candidate) {
        const ushort u = ch.unicode();
        if (u < 0x20 || ch == QChar('\\') || ch == QChar('/') || ch == QChar(':')
            || ch == QChar('*') || ch == QChar('?') || ch == QChar('"')
            || ch == QChar('<') || ch == QChar('>') || ch == QChar('|')) {
            continue;
        }
        sanitized.append(ch);
    }
    sanitized = sanitized.trimmed();
    while (sanitized.endsWith(QChar('.')) || sanitized.endsWith(QChar(' ')))
        sanitized.chop(1);
    if (sanitized.size() > 80)
        sanitized = sanitized.left(80).trimmed();
    if (sanitized.isEmpty())
        return dir;
    return QDir(dir).filePath(sanitized + QStringLiteral(".md"));
}

bool MainWindow::saveTab(int index, const QString &explicitPath)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return false;
    QWidget *tab = m_tabWidget->widget(index);
    TextEdit *edit = textEditAt(index);
    if (!tab || !edit)
        return false;

    const QString oldPath = tab->property(PROP_FILE_PATH).toString();
    QString filePath = explicitPath.isEmpty() ? oldPath : explicitPath;
    const bool isNewPath = !explicitPath.isEmpty() || filePath.isEmpty();
    if (filePath.isEmpty()) {
        const QString defaultPath = buildDefaultSavePath(edit->document(), m_lastDir);
        filePath = QFileDialog::getSaveFileName(
            this,
            tr("Save File"),
            defaultPath,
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

    const int encoding = tab->property(PROP_ENCODING).isValid()
        ? tab->property(PROP_ENCODING).toInt()
        : static_cast<int>(QStringConverter::Utf8);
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

    if (m_fileWatcher && !filePath.isEmpty())
        m_fileWatcher->removePath(QDir::cleanPath(filePath));
    QSaveFile file(filePath);
    file.setDirectWriteFallback(true);
    if (!file.open(QIODevice::WriteOnly)) {
        watchFilePath(filePath);
        QMessageBox::warning(this, tr("Save Error"),
            tr("Could not save file:\n%1\n\n%2").arg(filePath, file.errorString()));
        return false;
    }
    bool writeOk = true;
#ifdef Q_OS_WIN
    if (encoding == kEncodingEucJp) {
        const QByteArray bytes = encodeEucJpWin(outText, writeOk);
        if (writeOk && !bytes.isEmpty() && file.write(bytes) != bytes.size())
            writeOk = false;
    } else
#endif
    {
        QTextStream out(&file);
        out.setEncoding(static_cast<QStringConverter::Encoding>(encoding));
        out.setGenerateByteOrderMark(withBOM);
        out << outText;
        out.flush();
        writeOk = (out.status() == QTextStream::Ok);
    }
    if (!writeOk || !file.commit()) {
        watchFilePath(filePath);
        QMessageBox::warning(this, tr("Save Error"),
            tr("Could not save file:\n%1\n\n%2").arg(filePath, file.errorString()));
        return false;
    }
    {
        const QFileInfo savedFi(filePath);
        tab->setProperty(PROP_FILE_MTIME, savedFi.lastModified().toMSecsSinceEpoch());
        tab->setProperty(PROP_FILE_SIZE, savedFi.size());
    }
    if (isNewPath && !oldPath.isEmpty() && oldPath != filePath)
        unwatchFilePath(oldPath);
    watchFilePath(filePath);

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
            const bool inSpecialMode = tab->property(PROP_DIFF_MODE).toBool()
                || tab->property(PROP_MINDMAP_MODE).toBool();
            if (auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1))) {
                if (isMarkdown) {
                    preview->document()->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
                    if (!inSpecialMode) {
                        preview->show();
                        const int w = qMax(200, splitter->width());
                        if (splitter->count() >= 5)
                            splitter->setSizes({w / 2, w - w / 2, 0, 0, 0});
                        else
                            splitter->setSizes({w / 2, w - w / 2, 0, 0});
                    }
                    preview->setMarkdown(edit->document());
                    edit->updateSearchMarkers();
                } else {
                    preview->clear();
                    if (!inSpecialMode) {
                        preview->hide();
                        const int w = qMax(200, splitter->width());
                        if (splitter->count() >= 5)
                            splitter->setSizes({w, 0, 0, 0, 0});
                        else
                            splitter->setSizes({w, 0, 0, 0});
                    }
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
    if (!m_tabWidget)
        return;
    const int index = m_tabWidget->currentIndex();
    if (index < 0)
        return;
    TextEdit *de = currentDiffEdit();
    if (de && de->isVisible() && activeTextEdit() == de)
        saveDiffPeer(index);
    else
        saveTab(index);
}

void MainWindow::onSaveAs()
{
    if (!m_tabWidget)
        return;
    const int index = m_tabWidget->currentIndex();
    if (index < 0)
        return;
    QWidget *tab = m_tabWidget->widget(index);
    TextEdit *de = currentDiffEdit();
    const bool isDiffPeer = (de && de->isVisible() && activeTextEdit() == de);
    QString initPath;
    if (isDiffPeer) {
        initPath = tab ? tab->property(PROP_DIFF_PEER_PATH).toString() : QString();
        if (initPath.isEmpty())
            initPath = m_lastDir.isEmpty() ? QDir::currentPath() : m_lastDir;
    } else {
        initPath = tab ? tab->property(PROP_FILE_PATH).toString() : QString();
        if (initPath.isEmpty()) {
            TextEdit *edit = textEditAt(index);
            initPath = buildDefaultSavePath(edit ? edit->document() : nullptr, m_lastDir);
        }
    }
    const QString filePath = QFileDialog::getSaveFileName(
        this,
        isDiffPeer ? tr("Save Diff Peer File As") : tr("Save As"),
        initPath,
        tr("Markdown Files (*.md);;Text Files (*.txt);;All Files (*)"));
    if (filePath.isEmpty())
        return;
    if (isDiffPeer)
        saveDiffPeer(index, filePath);
    else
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
    int encoding = static_cast<int>(QStringConverter::Utf8);
    bool withBOM = false;
    bool useCRLF = false;
    bool decodeError = false;
    QString errMsg;
    if (!readTextFileWithMeta(filePath, text, encoding, withBOM, useCRLF, errMsg, &decodeError)) {
        QMessageBox::warning(this, tr("Open Error"),
            tr("Could not open file:\n%1\n\n%2").arg(filePath, errMsg));
        return false;
    }
    if (decodeError) {
        QMessageBox::warning(this, tr("Encoding Warning"),
            tr("Some characters in '%1' could not be decoded cleanly.\nSaving may overwrite the original data.").arg(fi.fileName()));
    }

    const bool isMarkdown = (fi.suffix().compare(QStringLiteral("md"), Qt::CaseInsensitive) == 0
        || fi.suffix().compare(QStringLiteral("markdown"), Qt::CaseInsensitive) == 0);
    if (isMarkdown) {
        text.replace(QChar('\t'), QStringLiteral("  "));
    }
    m_lastDir = fi.absolutePath();

    // カレントタブが未保存変更なしの空の無題タブ（通常モード）なら再利用し、そうでなければ新規タブを追加
    QWidget *curTab = m_tabWidget->currentWidget();
    TextEdit *edit = currentTextEdit();
    bool reuseTab = (curTab != nullptr && edit != nullptr
        && curTab->property(PROP_FILE_PATH).toString().isEmpty()
        && !curTab->property(PROP_DIFF_MODE).toBool()
        && !curTab->property(PROP_MINDMAP_MODE).toBool()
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
    QWidget *activeTab = m_tabWidget->currentWidget();
    if (activeTab) {
        activeTab->setProperty(PROP_ENCODING, static_cast<int>(encoding));
        activeTab->setProperty(PROP_WITH_BOM, withBOM);
        activeTab->setProperty(PROP_USE_CRLF, useCRLF);
        activeTab->setProperty(PROP_FILE_MTIME, fi.lastModified().toMSecsSinceEpoch());
        activeTab->setProperty(PROP_FILE_SIZE, fi.size());
    }
    watchFilePath(cleanPath);
    updateEncodingCombo();

    m_loadingFile = true;
    edit->setMarkdownHighlight(isMarkdown);
    edit->setPlainText(text);
    edit->document()->setModified(false);
    m_loadingFile = false;
    updateTabTitle(activeTab);
    if (MarkdownPreviewQ *preview = currentPreviewEdit()) {
        auto *splitter = qobject_cast<QSplitter *>(activeTab);
        if (isMarkdown) {
            preview->document()->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
            preview->setMarkdown(edit->document());
            if (splitter && splitter->count() >= 6) {
                if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                    proto->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
            }
            if (splitter)
                syncPreviewPaneVisibility(splitter);
            edit->updateSearchMarkers();
            edit->viewport()->update();
        } else {
            preview->clear();
            if (splitter && splitter->count() >= 6) {
                if (auto *proto = dynamic_cast<MarkdownPreview *>(splitter->widget(5)))
                    proto->clear();
            }
            if (splitter)
                syncPreviewPaneVisibility(splitter);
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

void MainWindow::watchFilePath(const QString &cleanPath)
{
    if (!m_fileWatcher || cleanPath.isEmpty())
        return;
    const QString norm = QDir::cleanPath(cleanPath);
    if (!QFileInfo::exists(norm))
        return;
    if (!m_fileWatcher->files().contains(norm))
        m_fileWatcher->addPath(norm);
}

void MainWindow::unwatchFilePath(const QString &cleanPath)
{
    if (!m_fileWatcher || cleanPath.isEmpty())
        return;
    const QString norm = QDir::cleanPath(cleanPath);
    if (m_tabWidget) {
        for (int i = 0; i < m_tabWidget->count(); ++i) {
            if (QWidget *tab = m_tabWidget->widget(i)) {
                const QString tp = QDir::cleanPath(tab->property(PROP_FILE_PATH).toString());
                if (tp.compare(norm, Qt::CaseInsensitive) == 0)
                    return;
            }
        }
    }
    m_fileWatcher->removePath(norm);
}

void MainWindow::onWatchedFileChanged(const QString &path)
{
    if (path.isEmpty() || m_automationMode)
        return;
    const QString norm = QDir::cleanPath(path);
    //	外部ツールのアトミック保存（リネーム置換）や複数回書き込みの完了を待ってから再読込チェックする
    QTimer::singleShot(120, this, [this, norm]() {
        checkExternalFileChanges(norm);
    });
}

void MainWindow::checkExternalFileChanges(const QString &onlyPath)
{
    if (m_checkingExternalChanges || m_loadingFile || m_automationMode || !m_tabWidget)
        return;
    m_checkingExternalChanges = true;
    const QString filterPath = onlyPath.isEmpty() ? QString() : QDir::cleanPath(onlyPath);

    for (int i = 0; i < m_tabWidget->count(); ++i) {
        QWidget *tab = m_tabWidget->widget(i);
        TextEdit *edit = textEditAt(i);
        if (!tab || !edit)
            continue;
        const QString tabPath = QDir::cleanPath(tab->property(PROP_FILE_PATH).toString());
        if (tabPath.isEmpty())
            continue;
        if (!filterPath.isEmpty() && tabPath.compare(filterPath, Qt::CaseInsensitive) != 0)
            continue;

        QFileInfo fi(tabPath);
        if (!fi.exists() || !fi.isFile())
            continue;
        //	アトミック保存で監視対象から外れていた場合は再登録
        watchFilePath(tabPath);

        const qint64 curMtime = fi.lastModified().toMSecsSinceEpoch();
        const qint64 curSize = fi.size();
        const bool hasMeta = tab->property(PROP_FILE_MTIME).isValid();
        const qint64 prevMtime = tab->property(PROP_FILE_MTIME).toLongLong();
        const qint64 prevSize = tab->property(PROP_FILE_SIZE).toLongLong();
        if (hasMeta && curMtime == prevMtime && curSize == prevSize)
            continue;

        //	同じ変更に対して重複ダイアログが出ないよう先にメタデータを更新
        tab->setProperty(PROP_FILE_MTIME, curMtime);
        tab->setProperty(PROP_FILE_SIZE, curSize);

        if (edit->document()->isModified()) {
            const QMessageBox::StandardButton ret = QMessageBox::question(
                this,
                tr("File Modified Externally"),
                tr("'%1' has been modified outside viMarkdown.\nDo you want to reload it? (Unsaved changes will be lost.)").arg(fi.fileName()),
                QMessageBox::Yes | QMessageBox::No,
                QMessageBox::No);
            if (ret == QMessageBox::Yes)
                reloadTabFromDisk(i);
        } else {
            reloadTabFromDisk(i);
        }
    }
    m_checkingExternalChanges = false;
}

bool MainWindow::reloadTabFromDisk(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return false;
    QWidget *tab = m_tabWidget->widget(index);
    TextEdit *edit = textEditAt(index);
    if (!tab || !edit)
        return false;
    const QString filePath = tab->property(PROP_FILE_PATH).toString();
    if (filePath.isEmpty())
        return false;

    QString text;
    int encoding = static_cast<int>(QStringConverter::Utf8);
    bool withBOM = false;
    bool useCRLF = false;
    QString errMsg;
    if (!readTextFileWithMeta(filePath, text, encoding, withBOM, useCRLF, errMsg))
        return false;

    const QFileInfo fi(filePath);
    const bool isMarkdown = (fi.suffix().compare(QStringLiteral("md"), Qt::CaseInsensitive) == 0
        || fi.suffix().compare(QStringLiteral("markdown"), Qt::CaseInsensitive) == 0);
    if (isMarkdown)
        text.replace(QChar('\t'), QStringLiteral("  "));

    const int prevCursorPos = static_cast<int>(edit->textCursor().position());
    const int prevScroll = edit->verticalScrollBar() ? edit->verticalScrollBar()->value() : 0;

    tab->setProperty(PROP_ENCODING, static_cast<int>(encoding));
    tab->setProperty(PROP_WITH_BOM, withBOM);
    tab->setProperty(PROP_USE_CRLF, useCRLF);
    tab->setProperty(PROP_FILE_MTIME, fi.lastModified().toMSecsSinceEpoch());
    tab->setProperty(PROP_FILE_SIZE, fi.size());

    m_loadingFile = true;
    edit->setMarkdownHighlight(isMarkdown);
    edit->setPlainText(text);
    edit->document()->setModified(false);
    {
        TextCursor cur = edit->textCursor();
        cur.setPosition(qBound(0, prevCursorPos, static_cast<int>(edit->document()->characterCount())));
        edit->setTextCursor(cur);
    }
    if (QScrollBar *sb = edit->verticalScrollBar())
        sb->setValue(qBound(sb->minimum(), prevScroll, sb->maximum()));
    m_loadingFile = false;

    if (auto *splitter = qobject_cast<QSplitter *>(tab)) {
        if (auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1))) {
            if (isMarkdown) {
                preview->document()->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
                preview->setMarkdown(edit->document());
                preview->setCursorFromSrcPos(static_cast<int>(edit->textCursor().position()), -1);
            } else {
                preview->clear();
            }
        }
        if (splitter->count() >= 6) {
            if (auto *rich = dynamic_cast<MarkdownPreview *>(splitter->widget(5))) {
                if (isMarkdown) {
                    rich->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
                    rich->setMarkdown(edit->document());
                    rich->setCursorFromSrcPos(static_cast<int>(edit->textCursor().position()), -1);
                } else {
                    rich->clear();
                }
            }
        }
    }
    edit->updateSearchMarkers();
    edit->viewport()->update();
    updateOutlineForTab(tab);
    if (tab->property(PROP_MINDMAP_MODE).toBool())
        updateMindMapForTab(tab);
    if (tab->property(PROP_DIFF_MODE).toBool())
        scheduleDiffUpdate(tab);
    updateTabTitle(tab);
    if (index == m_tabWidget->currentIndex()) {
        updateEncodingCombo();
        updateUndoRedoEnabled();
    }
    statusBar()->showMessage(tr("Reloaded (modified externally): %1").arg(fi.fileName()), 5000);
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

void MainWindow::addToRecentDiffFiles(const QString &fullPath)
{
    if (fullPath.isEmpty())
        return;
    const QString clean = QDir::cleanPath(fullPath);
    QSettings settings;
    QStringList recent = settings.value(KEY_RECENT_DIFF_FILES).toStringList();
    int ix;
    while ((ix = recent.indexOf(clean)) >= 0)
        recent.removeAt(ix);
    recent.push_front(clean);
    while (recent.size() > N_RECENT_FILES)
        recent.pop_back();
    settings.setValue(KEY_RECENT_DIFF_FILES, recent);
}

void MainWindow::onAboutToShow_RecentDiffFiles()
{
    if (!m_recentDiffMenu)
        return;
    m_recentDiffMenu->clear();
    QSettings settings;
    const QStringList recent = settings.value(KEY_RECENT_DIFF_FILES).toStringList();
    if (recent.isEmpty()) {
        QAction *emptyAct = m_recentDiffMenu->addAction(tr("(Empty)"));
        emptyAct->setEnabled(false);
        return;
    }
    int k = 0;
    for (const QString &fullPathRaw : recent) {
        QString key;
        if (++k <= 10)
            key = QString::number(k % 10);
        else
            key = QChar(u'A' + k - 11);
        const QString fullPath = QDir::cleanPath(fullPathRaw);
        QAction *act = m_recentDiffMenu->addAction(QStringLiteral("&%1 %2").arg(key, fullPath));
        connect(act, &QAction::triggered, this, [this, fullPath, fullPathRaw]() {
            if (!diffWithFilePath(fullPath)) {
                QSettings s;
                QStringList list = s.value(KEY_RECENT_DIFF_FILES).toStringList();
                list.removeAll(fullPath);
                list.removeAll(fullPathRaw);
                s.setValue(KEY_RECENT_DIFF_FILES, list);
            }
        });
    }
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

void MainWindow::configureDefaultPrinter(QPrinter &printer) const
{
    QPageSize::PageSizeId psId;
    if (m_printPageSizeId >= 0) {
        psId = static_cast<QPageSize::PageSizeId>(m_printPageSizeId);
    } else {
        const int lang = QSettings().value(KEY_LANGUAGE, SystemDefault).toInt();
        const bool isJapanese = (lang == Japanese)
            || (lang == SystemDefault && QLocale::system().language() == QLocale::Japanese);
        psId = isJapanese ? QPageSize::A4 : QPageSize::Letter;
    }
    printer.setPageSize(QPageSize(psId));
    printer.setPageOrientation(m_printLandscape ? QPageLayout::Landscape : QPageLayout::Portrait);
    printer.setPageMargins(
        QMarginsF(m_printMarginLeftMm, m_printMarginTopMm, m_printMarginRightMm, m_printMarginBottomMm),
        QPageLayout::Millimeter);
    printer.setFullPage(true);
}

void MainWindow::onExportPDF()
{
    MarkdownPreview *richPreview = m_useRichTextEditPreview ? currentRichPreview() : nullptr;
    MarkdownPreviewQ *preview = richPreview ? nullptr : currentPreviewEdit();
    if (!richPreview && !preview)
        return;

    QString defaultPath;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty()) {
            const QFileInfo fi(filePath);
            defaultPath = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".pdf");
        } else if (m_tabWidget) {
            QString title = curTab->property(PROP_BASE_TITLE).toString();
            if (title.isEmpty())
                title = QStringLiteral("Untitled");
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
    configureDefaultPrinter(printer);
    printer.setOutputFileName(fileName);
    if (richPreview)
        richPreview->print(&printer, m_previewFontSize, currentPrintDocFileName());
    else
        preview->print(&printer, m_previewFontSize, currentPrintDocFileName());
    statusBar()->showMessage(tr("PDF exported: %1").arg(fileName), 5000);
}

void MainWindow::onExportHTML()
{
    MarkdownPreview *richPreview = m_useRichTextEditPreview ? currentRichPreview() : nullptr;
    MarkdownPreviewQ *preview = richPreview ? nullptr : currentPreviewEdit();
    if (!richPreview && (!preview || !preview->document()))
        return;

    QString defaultPath;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty()) {
            const QFileInfo fi(filePath);
            defaultPath = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".html");
        } else if (m_tabWidget) {
            QString title = curTab->property(PROP_BASE_TITLE).toString();
            if (title.isEmpty())
                title = QStringLiteral("Untitled");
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

    QString html;
    if (richPreview) {
        html = richPreview->toHtml(QFileInfo(fileName).completeBaseName());
    } else {
        QTextDocument *doc = preview->document();
        html = doc->toHtml();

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
    MarkdownPreview *richPreview = m_useRichTextEditPreview ? currentRichPreview() : nullptr;
    MarkdownPreviewQ *preview = richPreview ? nullptr : currentPreviewEdit();
    if (!richPreview && (!preview || !preview->document()))
        return;

    QString defaultPath;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty()) {
            const QFileInfo fi(filePath);
            defaultPath = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".odt");
        } else if (m_tabWidget) {
            QString title = curTab->property(PROP_BASE_TITLE).toString();
            if (title.isEmpty())
                title = QStringLiteral("Untitled");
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

    const bool ok = richPreview
        ? richPreview->exportOdt(fileName)
        : QTextDocumentWriter(fileName, "ODF").write(preview->document());
    if (!ok) {
        QMessageBox::warning(this, tr("Export as ODT"), tr("Cannot write file:\n%1").arg(fileName));
        return;
    }
    statusBar()->showMessage(tr("ODT exported: %1").arg(fileName), 5000);
}

void MainWindow::onExportTeX()
{
    TextEdit *edit = currentTextEdit();
    MarkdownPreview *richPreview = currentRichPreview();
    if (!edit && !richPreview)
        return;

    QString defaultPath;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty()) {
            const QFileInfo fi(filePath);
            defaultPath = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".tex");
        } else if (m_tabWidget) {
            QString title = curTab->property(PROP_BASE_TITLE).toString();
            if (title.isEmpty())
                title = QStringLiteral("Untitled");
            defaultPath = QDir::currentPath() + QLatin1Char('/') + title + QStringLiteral(".tex");
        }
    }

    QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Export as LaTeX"),
        defaultPath,
        tr("LaTeX Files (*.tex)"));
    if (fileName.isEmpty())
        return;
    if (!fileName.endsWith(QStringLiteral(".tex"), Qt::CaseInsensitive))
        fileName += QStringLiteral(".tex");

    const QString docTitle = QFileInfo(fileName).completeBaseName();
    QString tex;
    if (richPreview && m_useRichTextEditPreview) {
        tex = richPreview->toLaTeX(docTitle);
    } else {
        MarkdownPreview tmp;
        tmp.setFont(QFont(m_previewFontFamily, m_previewFontSize));
        tmp.setPrintMarginsMm(m_printMarginLeftMm, m_printMarginRightMm, m_printMarginTopMm, m_printMarginBottomMm);
        tmp.setPrintPageFormat(m_printPageSizeId, m_printLandscape);
        tmp.setPrintColumns(m_printColumns);
        tmp.setMarkdown(edit ? edit->toPlainText() : QString());
        tex = tmp.toLaTeX(docTitle);
    }

    QSaveFile file(fileName);
    file.setDirectWriteFallback(true);
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Export as LaTeX"), tr("Cannot write file:\n%1").arg(fileName));
        return;
    }
    const QByteArray utf8 = tex.toUtf8();
    if (file.write(utf8) != utf8.size() || !file.commit()) {
        QMessageBox::warning(this, tr("Export as LaTeX"), tr("Cannot write file:\n%1").arg(fileName));
        return;
    }
    statusBar()->showMessage(tr("LaTeX exported: %1").arg(fileName), 5000);
}

void MainWindow::onPrint()
{
    MarkdownPreview *richPreview = m_useRichTextEditPreview ? currentRichPreview() : nullptr;
    MarkdownPreviewQ *preview = richPreview ? nullptr : currentPreviewEdit();
    if (!richPreview && !preview)
        return;

    QPrinter printer(QPrinter::HighResolution);
    configureDefaultPrinter(printer);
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

    if (richPreview)
        richPreview->print(&printer, m_previewFontSize, currentPrintDocFileName());
    else
        preview->print(&printer, m_previewFontSize, currentPrintDocFileName());
    statusBar()->showMessage(tr("Print completed."), 5000);
}

void MainWindow::onPrintPreview()
{
    MarkdownPreview *richPreview = m_useRichTextEditPreview ? currentRichPreview() : nullptr;
    MarkdownPreviewQ *preview = richPreview ? nullptr : currentPreviewEdit();
    if (!richPreview && !preview)
        return;

    QPrinter printer(QPrinter::HighResolution);
    configureDefaultPrinter(printer);
    const QString docFileName = currentPrintDocFileName();
    if (!docFileName.isEmpty())
        printer.setDocName(docFileName);
    QPrintPreviewDialog dialog(&printer, this);
    dialog.setWindowTitle(tr("Print Preview"));
    dialog.resize(900, 700);

    int previewPrintPt = m_previewFontSize;
    if (QToolBar *tb = dialog.findChild<QToolBar *>()) {
        tb->addSeparator();
        auto *lbl = new QLabel(tr(" Font Size: "), tb);
        auto *cb = new QComboBox(tb);
        QList<int> sizes = { 7, 8, 9, 10, 11, 12, 14, 16 };
        if (!sizes.contains(previewPrintPt)) {
            sizes.append(previewPrintPt);
            std::sort(sizes.begin(), sizes.end());
        }
        for (int pt : sizes)
            cb->addItem(QStringLiteral("%1 pt").arg(pt), pt);
        const int curIdx = cb->findData(previewPrintPt);
        if (curIdx >= 0)
            cb->setCurrentIndex(curIdx);
        tb->addWidget(lbl);
        tb->addWidget(cb);
        connect(cb, &QComboBox::currentIndexChanged, &dialog, [this, &dialog, cb, &previewPrintPt](int idx) {
            const int pt = cb->itemData(idx).toInt();
            if (pt <= 0 || pt == previewPrintPt)
                return;
            previewPrintPt = pt;
            applyPreviewFont(m_previewFontFamily, pt);
            QSettings settings;
            settings.setValue(KEY_PREVIEW_FONT_SIZE, m_previewFontSize);
            if (QPrintPreviewWidget *ppw = dialog.findChild<QPrintPreviewWidget *>())
                ppw->updatePreview();
        });
        tb->addSeparator();
        QAction *actPageSettings = tb->addAction(tr("Header/Footer..."));
        connect(actPageSettings, &QAction::triggered, &dialog, [this, &dialog, &printer, cb, &previewPrintPt]() {
            onSettings(3);
            configureDefaultPrinter(printer);
            if (m_previewFontSize != previewPrintPt) {
                previewPrintPt = m_previewFontSize;
                QSignalBlocker sb(cb);
                int idx = cb->findData(previewPrintPt);
                if (idx < 0) {
                    cb->addItem(QStringLiteral("%1 pt").arg(previewPrintPt), previewPrintPt);
                    idx = cb->findData(previewPrintPt);
                }
                if (idx >= 0)
                    cb->setCurrentIndex(idx);
            }
            if (QPrintPreviewWidget *ppw = dialog.findChild<QPrintPreviewWidget *>())
                ppw->updatePreview();
        });
    }

    connect(&dialog, &QPrintPreviewDialog::paintRequested, this, [richPreview, preview, &previewPrintPt, docFileName](QPrinter *p) {
        if (richPreview)
            richPreview->print(p, previewPrintPt, docFileName);
        else
            preview->print(p, previewPrintPt, docFileName);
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

static bool parseExEditFileArg(const QString &raw, QString &outCmdPrefix, QString &outDirPart, QString &outNamePrefix)
{
    if (!raw.startsWith(QChar(':')))
        return false;
    qsizetype p = 1;
    const qsizetype len = raw.size();
    while (p < len && raw[p].isSpace())
        ++p;
    const qsizetype cmdStart = p;
    while (p < len && raw[p].isLetter())
        ++p;
    const QString cmd = raw.mid(cmdStart, p - cmdStart);
    if (cmd != QStringLiteral("e") && cmd != QStringLiteral("edit"))
        return false;
    if (p < len && raw[p] == QChar('!'))
        ++p;
    if (p >= len || !raw[p].isSpace())
        return false;
    while (p < len && raw[p].isSpace())
        ++p;
    outCmdPrefix = raw.left(p);
    const QString arg = raw.mid(p);
    const qsizetype sep = qMax(arg.lastIndexOf(QChar('/')), arg.lastIndexOf(QChar('\\')));
    if (sep >= 0) {
        outDirPart = arg.left(sep + 1);
        outNamePrefix = arg.mid(sep + 1);
    } else {
        outDirPart.clear();
        outNamePrefix = arg;
    }
    return true;
}

void MainWindow::hideViCmdFileCompleter()
{
    if (m_cmdFilePopup)
        m_cmdFilePopup->hide();
}

void MainWindow::showViCmdFileCompleter()
{
    if (!m_cmdLine || !m_cmdLine->isVisible())
        return;
    QString cmdPrefix, dirPart, namePrefix;
    if (!parseExEditFileArg(m_cmdLine->text(), cmdPrefix, dirPart, namePrefix)) {
        hideViCmdFileCompleter();
        return;
    }
    if (!m_cmdFilePopup) {
        m_cmdFilePopup = new QListWidget(this);
        m_cmdFilePopup->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        m_cmdFilePopup->setFocusPolicy(Qt::NoFocus);
        m_cmdFilePopup->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_cmdFilePopup->setSelectionMode(QAbstractItemView::SingleSelection);
        connect(m_cmdFilePopup, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            if (item && m_cmdFilePopup) {
                m_cmdFilePopup->setCurrentItem(item);
                applyViCmdFileCompletion();
            }
        });
    }
    updateViCmdFileCompleter(m_cmdLine->text());
}

void MainWindow::updateViCmdFileCompleter(const QString &raw)
{
    if (!m_cmdLine || !m_cmdFilePopup)
        return;
    QString cmdPrefix, dirPart, namePrefix;
    if (!parseExEditFileArg(raw, cmdPrefix, dirPart, namePrefix)) {
        m_cmdFilePopup->hide();
        return;
    }

    QString dirPath = dirPart;
    if (dirPath == QStringLiteral("~/") || dirPath == QStringLiteral("~\\"))
        dirPath = QDir::homePath();
    else if (dirPath.startsWith(QStringLiteral("~/")) || dirPath.startsWith(QStringLiteral("~\\")))
        dirPath = QDir::homePath() + dirPath.mid(1);
    if (dirPath.isEmpty())
        dirPath = QDir::currentPath();
    else if (QDir::isRelativePath(dirPath))
        dirPath = QDir(QDir::currentPath()).filePath(dirPath);

    QDir dir(dirPath);
    if (!dir.exists()) {
        m_cmdFilePopup->hide();
        return;
    }
    const QFileInfoList entries = dir.entryInfoList(
        QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
        QDir::DirsFirst | QDir::IgnoreCase | QDir::Name);

    QStringList prefixMatches;
    QStringList containsMatches;
    for (const QFileInfo &fi : entries) {
        const QString name = fi.isDir() ? (fi.fileName() + QChar('/')) : fi.fileName();
        if (namePrefix.isEmpty()) {
            prefixMatches.append(name);
        } else if (name.startsWith(namePrefix, Qt::CaseInsensitive)) {
            prefixMatches.append(name);
        } else if (name.contains(namePrefix, Qt::CaseInsensitive)) {
            containsMatches.append(name);
        }
    }
    QStringList candidates = prefixMatches + containsMatches;
    if (candidates.isEmpty()) {
        m_cmdFilePopup->hide();
        return;
    }

    m_cmdFilePopup->clear();
    m_cmdFilePopup->addItems(candidates);
    m_cmdFilePopup->setCurrentRow(0);

    const int rowH = qMax(18, m_cmdFilePopup->sizeHintForRow(0));
    const int visRows = qMin(static_cast<int>(candidates.size()), 12);
    const int popH = visRows * rowH + m_cmdFilePopup->frameWidth() * 2 + 4;
    const QFontMetrics fm(m_cmdFilePopup->font());
    int maxTextW = 0;
    for (const QString &cand : candidates)
        maxTextW = qMax(maxTextW, fm.horizontalAdvance(cand));
    const int scrollW = (static_cast<int>(candidates.size()) > visRows)
        ? m_cmdFilePopup->style()->pixelMetric(QStyle::PM_ScrollBarExtent)
        : 0;
    int popW = qMax(120, maxTextW + scrollW + m_cmdFilePopup->frameWidth() * 2 + 24);
    if (QScreen *scr = m_cmdLine->screen()) {
        const QRect avail = scr->availableGeometry();
        popW = qMin(popW, avail.width() - 16);
        QPoint pos = m_cmdLine->mapToGlobal(QPoint(0, -popH));
        if (pos.y() < avail.top())
            pos.setY(m_cmdLine->mapToGlobal(QPoint(0, m_cmdLine->height())).y());
        if (pos.x() + popW > avail.right())
            pos.setX(qMax(avail.left(), avail.right() - popW));
        m_cmdFilePopup->setGeometry(pos.x(), pos.y(), popW, popH);
    } else {
        const QPoint pos = m_cmdLine->mapToGlobal(QPoint(0, -popH));
        m_cmdFilePopup->setGeometry(pos.x(), pos.y(), popW, popH);
    }
    if (!m_cmdFilePopup->isVisible())
        m_cmdFilePopup->show();
    m_cmdFilePopup->raise();
}

void MainWindow::applyViCmdFileCompletion()
{
    if (!m_cmdLine || !m_cmdFilePopup || !m_cmdFilePopup->isVisible())
        return;
    QListWidgetItem *item = m_cmdFilePopup->currentItem();
    if (!item)
        return;
    QString cmdPrefix, dirPart, namePrefix;
    if (!parseExEditFileArg(m_cmdLine->text(), cmdPrefix, dirPart, namePrefix)) {
        hideViCmdFileCompleter();
        return;
    }
    const QString chosen = item->text();
    const QString newText = cmdPrefix + dirPart + chosen;
    {
        const QSignalBlocker sb(m_cmdLine);
        m_cmdLine->setText(newText);
        m_cmdLine->setCursorPosition(static_cast<int>(newText.size()));
    }
    if (chosen.endsWith(QChar('/'))) {
        //	ディレクトリ選択時は配下の候補を引き続き表示
        updateViCmdFileCompleter(newText);
    } else {
        hideViCmdFileCompleter();
    }
    m_cmdLine->setFocus();
}

void MainWindow::openViCmdLine(QChar prefix)
{
    if (!m_cmdLine) return;
    hideViCmdFileCompleter();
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
    if (m_cmdFilePopup && m_cmdFilePopup->isVisible())
        updateViCmdFileCompleter(raw);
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

static void forceImeOffForWidget(QWidget *w)
{
    if (QInputMethod *im = QGuiApplication::inputMethod())
        im->reset();
#ifdef Q_OS_WIN
    if (w) {
        if (HWND hwnd = reinterpret_cast<HWND>(w->effectiveWinId())) {
            if (HIMC himc = ImmGetContext(hwnd)) {
                ImmSetOpenStatus(himc, FALSE);
                ImmReleaseContext(hwnd, himc);
            }
        }
    }
#else
    Q_UNUSED(w);
#endif
}

void MainWindow::onViCmdLineReturn()
{
    if (!m_cmdLine) return;
    hideViCmdFileCompleter();
    QString raw = m_cmdLine->text();
    const bool wasIncSearch = m_incSearchActive;
    TextEdit *incEdit = static_cast<TextEdit *>(m_incSearchEdit.data());
    m_incSearchActive = false;
    m_incSearchEdit.clear();
    forceImeOffForWidget(m_cmdLine);
    m_cmdLine->hide();
    TextEdit *edit = currentTextEdit();
    if (edit)
        edit->setFocus();
    else
        setFocus();
    forceImeOffForWidget(this);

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
    cb.saveAll = [this]() {
        if (!m_tabWidget)
            return true;
        for (int i = 0; i < m_tabWidget->count(); ++i) {
            if (TextEdit *te = textEditAt(i); te && te->document()->isModified()) {
                if (!saveTab(i))
                    return false;
            }
            if (TextEdit *de = diffEditAt(i); de && de->document()->isModified()) {
                if (!saveDiffPeer(i))
                    return false;
            }
        }
        return true;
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
    cb.closeAll = [this](bool force) {
        if (force && m_tabWidget) {
            for (int i = 0; i < m_tabWidget->count(); ++i) {
                if (TextEdit *te = textEditAt(i))
                    te->document()->setModified(false);
                if (TextEdit *de = diffEditAt(i))
                    de->document()->setModified(false);
            }
        }
        close();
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
    if (obj == m_cmdLine && event->type() == QEvent::FocusOut) {
        hideViCmdFileCompleter();
    }
    if (obj == m_cmdLine && event->type() == QEvent::ShortcutOverride) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if ((ke->modifiers() & Qt::ControlModifier) && ke->key() == Qt::Key_Space) {
            ke->accept();
            return true;
        }
    }
    if (obj == m_cmdLine && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (((ke->modifiers() & Qt::ControlModifier) && ke->key() == Qt::Key_Space)
            || (ke->key() == Qt::Key_Tab && !(ke->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier)))) {
            showViCmdFileCompleter();
            return true;
        }
        if (m_cmdFilePopup && m_cmdFilePopup->isVisible()) {
            const int cnt = m_cmdFilePopup->count();
            const int cur = m_cmdFilePopup->currentRow();
            const bool ctrl = (ke->modifiers() & Qt::ControlModifier) != 0;
            if (ke->key() == Qt::Key_Escape || (ctrl && ke->key() == Qt::Key_BracketLeft)) {
                hideViCmdFileCompleter();
                return true;
            }
            if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                applyViCmdFileCompletion();
                return true;
            }
            if (ke->key() == Qt::Key_Down || (ctrl && ke->key() == Qt::Key_J)) {
                if (cnt > 0)
                    m_cmdFilePopup->setCurrentRow((cur + 1) % cnt);
                return true;
            }
            if (ke->key() == Qt::Key_Up || (ctrl && ke->key() == Qt::Key_K)) {
                if (cnt > 0)
                    m_cmdFilePopup->setCurrentRow((cur - 1 + cnt) % cnt);
                return true;
            }
            if (ke->key() == Qt::Key_PageDown) {
                if (cnt > 0)
                    m_cmdFilePopup->setCurrentRow(qMin(cnt - 1, qMax(0, cur) + 8));
                return true;
            }
            if (ke->key() == Qt::Key_PageUp) {
                if (cnt > 0)
                    m_cmdFilePopup->setCurrentRow(qMax(0, cur - 8));
                return true;
            }
        }
        if (ke->key() == Qt::Key_Escape
            || ((ke->modifiers() & Qt::ControlModifier) && ke->key() == Qt::Key_BracketLeft)) {
            hideViCmdFileCompleter();
            forceImeOffForWidget(m_cmdLine);
            m_cmdLine->hide();
            cancelViIncSearch();
            if (TextEdit *edit = currentTextEdit())
                edit->setFocus();
            else
                setFocus();
            forceImeOffForWidget(this);
            return true;
        }
        const bool willClearAll = m_cmdLine->hasSelectedText()
            && m_cmdLine->selectionStart() == 0
            && m_cmdLine->selectedText().size() >= m_cmdLine->text().size();
        if ((ke->key() == Qt::Key_Backspace && (m_cmdLine->text().size() <= 1 || willClearAll))
            || (ke->key() == Qt::Key_Delete && willClearAll)) {
            hideViCmdFileCompleter();
            forceImeOffForWidget(m_cmdLine);
            m_cmdLine->hide();
            cancelViIncSearch();
            if (TextEdit *edit = currentTextEdit())
                edit->setFocus();
            else
                setFocus();
            forceImeOffForWidget(this);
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

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event && event->type() == QEvent::ActivationChange && isActiveWindow()) {
        QTimer::singleShot(50, this, [this]() {
            checkExternalFileChanges();
        });
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        for (const QUrl &url : event->mimeData()->urls()) {
            if (url.isLocalFile()) {
                const QFileInfo fi(url.toLocalFile());
                if (fi.isFile() || fi.isDir()) {
                    event->acceptProposedAction();
                    return;
                }
            }
        }
    }
    QMainWindow::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent *event)
{
    if (!event->mimeData() || !event->mimeData()->hasUrls()) {
        QMainWindow::dropEvent(event);
        return;
    }
    bool handled = false;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (!url.isLocalFile())
            continue;
        const QString localPath = QDir::cleanPath(url.toLocalFile());
        const QFileInfo fi(localPath);
        if (fi.isFile()) {
            openFile(localPath);
            handled = true;
        } else if (fi.isDir()) {
            updateDirBar(localPath);
            if (m_dirDock)
                m_dirDock->show();
            handled = true;
        }
    }
    if (handled) {
        event->acceptProposedAction();
        activateWindow();
        raise();
    } else {
        QMainWindow::dropEvent(event);
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_fullScreenMindMapWin)
        m_fullScreenMindMapWin->close();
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
    int headingNumBase = 0;
    int headingNums[6] = {0, 0, 0, 0, 0, 0};
    for (int ln = 0; ln < nLines; ++ln) {
        if (mgr.lineType(ln) != LineMgr::LT_HEADING)
            continue;
        QString line = doc->findBlockByNumber(ln).text();
        if (line.endsWith(QChar('\n'))) line.chop(1);
        if (line.endsWith(QChar('\r'))) line.chop(1);

        int level = 0;
        while (level < line.size() && level < 6 && line[level] == QChar('#'))
            ++level;
        QString headingText;
        if (level > 0) {
            qsizetype pos = level;
            while (pos < line.size() && (line[pos] == QChar(' ') || line[pos] == QChar('\t')))
                ++pos;
            headingText = line.mid(pos);
        } else {
            //	青空文庫の見出し注記（［＃Ｎ字下げ］第一夜［＃「第一夜」は大/中/小見出し］等）
            QString body = line;
            qsizetype lead = 0;
            while (lead < body.size() && (body[lead] == QChar(' ') || body[lead] == QChar('\t')))
                ++lead;
            if (lead + 5 < body.size() && body[lead] == QChar(0xFF3B) && body[lead + 1] == QChar(0xFF03)) {
                const qsizetype closePos = body.indexOf(QChar(0xFF3D), lead + 2);
                if (closePos > lead + 2) {
                    const QString inner = body.mid(lead + 2, closePos - (lead + 2)).trimmed();
                    if (inner.endsWith(QStringLiteral("字下げ")) && !inner.startsWith(QStringLiteral("ここから")))
                        body = body.mid(closePos + 1);
                }
            }
            qsizetype endPos = body.size();
            while (endPos > 0 && (body[endPos - 1] == QChar(' ') || body[endPos - 1] == QChar('\t')))
                --endPos;
            if (endPos >= 8 && body[endPos - 1] == QChar(0xFF3D)) {
                const qsizetype openPos = body.lastIndexOf(QStringLiteral("［＃"), endPos - 2);
                if (openPos > 0) {
                    const QString inner = body.mid(openPos + 2, (endPos - 1) - (openPos + 2)).trimmed();
                    if (inner.contains(QStringLiteral("」は"))) {
                        if (inner.endsWith(QStringLiteral("大見出し"))) level = 2;
                        else if (inner.endsWith(QStringLiteral("中見出し"))) level = 3;
                        else if (inner.endsWith(QStringLiteral("小見出し"))) level = 4;
                        if (level > 0)
                            headingText = body.left(openPos).trimmed();
                    }
                }
            }
            if (level == 0) {
                level = mgr.headingLevel(ln);
                if (level > 0)
                    headingText = body.trimmed();
            }
            if (level == 0 || headingText.isEmpty())
                continue;
        }
        if (headingText.size() >= 2 && headingText[0] == QChar('1') && headingText[1] == QChar('.')
            && (headingText.size() == 2 || headingText[2] == QChar(' ') || headingText[2] == QChar('\t')))
        {
            qsizetype rp = 2;
            while (rp < headingText.size() && (headingText[rp] == QChar(' ') || headingText[rp] == QChar('\t')))
                ++rp;
            if (headingNumBase == 0)
                headingNumBase = level;
            const int rel = qBound(0, level - headingNumBase, 5);
            ++headingNums[rel];
            for (int k = rel + 1; k < 6; ++k)
                headingNums[k] = 0;
            QString numStr;
            if (rel == 0) {
                numStr = QStringLiteral("%1. ").arg(headingNums[0]);
            } else {
                numStr = QString::number(headingNums[0]);
                for (int k = 1; k <= rel; ++k) {
                    numStr.append(QChar('.'));
                    numStr.append(QString::number(headingNums[k]));
                }
                numStr.append(QChar(' '));
            }
            headingText = numStr + headingText.mid(rp);
        }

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

void MainWindow::recordJump(QWidget *fromTab, int fromPos, QWidget *toTab, int toPos)
{
    if (m_navigatingJumpHistory || !fromTab || !toTab)
        return;
    if (fromTab == toTab && fromPos == toPos)
        return;
    if (m_jumpHistoryIdx >= 0 && m_jumpHistoryIdx + 1 < m_jumpHistory.size())
        m_jumpHistory.resize(m_jumpHistoryIdx + 1);
    if (m_jumpHistory.isEmpty()
        || m_jumpHistory[m_jumpHistoryIdx].tab != fromTab
        || m_jumpHistory[m_jumpHistoryIdx].srcPos != fromPos)
    {
        m_jumpHistory.append({fromTab, qMax(0, fromPos)});
    }
    m_jumpHistory.append({toTab, qMax(0, toPos)});
    constexpr int kMaxJumpHistory = 100;
    if (m_jumpHistory.size() > kMaxJumpHistory) {
        const int excess = static_cast<int>(m_jumpHistory.size()) - kMaxJumpHistory;
        m_jumpHistory.remove(0, excess);
    }
    m_jumpHistoryIdx = static_cast<int>(m_jumpHistory.size()) - 1;
}

void MainWindow::navigateJumpHistory(int delta)
{
    if (!m_tabWidget || m_jumpHistory.isEmpty() || delta == 0)
        return;

    //	現在位置が履歴の現在エントリと異なっていれば更新しておく（戻る後に再度進むときの精度向上）
    if (m_jumpHistoryIdx >= 0 && m_jumpHistoryIdx < m_jumpHistory.size()) {
        QWidget *curTab = m_tabWidget->currentWidget();
        if (TextEdit *curEdit = currentTextEdit(); curTab && curEdit) {
            const int curPos = static_cast<int>(curEdit->textCursor().position());
            if (m_jumpHistory[m_jumpHistoryIdx].tab == curTab)
                m_jumpHistory[m_jumpHistoryIdx].srcPos = curPos;
        }
    }

    const int step = (delta < 0) ? -1 : 1;
    int nextIdx = m_jumpHistoryIdx + step;
    while (nextIdx >= 0 && nextIdx < m_jumpHistory.size()) {
        QWidget *targetTab = m_jumpHistory[nextIdx].tab;
        if (targetTab && m_tabWidget->indexOf(targetTab) >= 0)
            break;
        nextIdx += step;
    }
    if (nextIdx < 0 || nextIdx >= m_jumpHistory.size())
        return;

    const JumpEntry entry = m_jumpHistory[nextIdx];
    const int tabIdx = m_tabWidget->indexOf(entry.tab);
    if (tabIdx < 0)
        return;

    //	現在フォーカスがプレビュー側にあれば、復元後もプレビュー側へフォーカスを戻す
    bool focusWasPreview = false;
    if (QWidget *fw = QApplication::focusWidget()) {
        if (MarkdownPreviewQ *curPrev = currentPreviewEdit())
            focusWasPreview = (fw == curPrev || curPrev->isAncestorOf(fw));
    }

    m_navigatingJumpHistory = true;
    m_jumpHistoryIdx = nextIdx;
    m_tabWidget->setCurrentIndex(tabIdx);
    if (auto *splitter = qobject_cast<QSplitter *>(entry.tab.data())) {
        if (auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0))) {
            const TextDocument::pos_t maxPos = edit->document()->characterCount();
            const TextDocument::pos_t targetPos = qBound(static_cast<TextDocument::pos_t>(0),
                                                         static_cast<TextDocument::pos_t>(entry.srcPos), maxPos);
            TextCursor cur(edit->document());
            cur.setPosition(targetPos);
            edit->setTextCursor(cur);
            const ViewLineMgr &mgr = edit->document()->lineMgr();
            const int ln = mgr.lineAtPos(targetPos);
            if (QScrollBar *sb = edit->verticalScrollBar()) {
                const int vl = edit->displayRowForViewLine(mgr.lineToViewLine(ln));
                sb->setValue(qBound(sb->minimum(), qMax(0, vl - 2), sb->maximum()));
            }
            if (auto *preview = dynamic_cast<MarkdownPreviewQ *>(splitter->widget(1))) {
                if (edit->markdownHighlight() && preview->isVisible()) {
                    preview->setCursorFromSrcPos(static_cast<int>(targetPos), -1);
                    preview->scrollToSourceLine(ln, 0.0);
                    if (focusWasPreview)
                        preview->setFocus();
                    else
                        edit->setFocus();
                } else {
                    edit->setFocus();
                }
            } else {
                edit->setFocus();
            }
        }
    }
    m_navigatingJumpHistory = false;
}

void MainWindow::onJumpBack()
{
    navigateJumpHistory(-1);
}

void MainWindow::onJumpForward()
{
    navigateJumpHistory(1);
}

void MainWindow::onOutlineItemClicked(QTreeWidgetItem *item, int column)
{
    Q_UNUSED(column);
    if (!item || !m_tabWidget)
        return;

    QWidget *prevTab = m_tabWidget->currentWidget();
    TextEdit *prevEdit = currentTextEdit();
    const int prevPos = prevEdit ? static_cast<int>(prevEdit->textCursor().position()) : 0;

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
            const TextDocument::pos_t dstPos = mgr.lineStartPos(targetLine);
            TextCursor cur(edit->document());
            cur.setPosition(dstPos);
            edit->setTextCursor(cur);
            edit->verticalScrollBar()->setValue(mgr.lineToViewLine(targetLine));
            if (prevTab)
                recordJump(prevTab, prevPos, tabWidget, static_cast<int>(dstPos));
        }
    }
    edit->setFocus();
}

static const QString &authPasswordHash()
{
    static const QString PASSWORD_HASH = QStringLiteral("acf1983a74876e026faca476a03b7fc21dd85ce24aad212a1b7672602de9b776");
    return PASSWORD_HASH;
}

static QString hashAuthPassword(const QString &password)
{
    return QString::fromLatin1(QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha256).toHex());
}

static bool checkAuthPassword(const QString &password)
{
    return hashAuthPassword(password) == authPasswordHash();
}

static bool checkStoredAuthPassword(const QString &stored)
{
    return stored == authPasswordHash() || hashAuthPassword(stored) == authPasswordHash();
}

void MainWindow::onAction_UserAuth()
{
    QSettings settings;
    const int prevUserType = settings.value(KEY_USER_TYPE, UT_TRIAL).toInt();
    QString authPassword = settings.value(KEY_AUTH_PASSWORD, QString()).toString();
    int authPasswordLen = settings.value(KEY_AUTH_PASSWORD_LEN, 0).toInt();

    const bool authenticated = (prevUserType == UT_COMMERCIAL && checkStoredAuthPassword(authPassword));
    UserAuthDialog dlg(this, prevUserType, authenticated, authPasswordLen);
    if (dlg.exec() != QDialog::Accepted)
        return;

    int newUserType = dlg.userType();
    if (newUserType == UT_COMMERCIAL) {
        //	商用ユーザの場合はパスワード照合（既に認証済みで未変更または空欄OKの場合は維持）
        if (authenticated && (dlg.isAuthenticated() || dlg.password().isEmpty())) {
            authPassword = authPasswordHash();
        } else if (!checkAuthPassword(dlg.password())) {
            QMessageBox::warning(this, tr("User Authentication"), tr("Incorrect password."));
            return;
        } else {
            authPassword = hashAuthPassword(dlg.password());
            authPasswordLen = static_cast<int>(dlg.password().size());
            QMessageBox::information(this, tr("User Authentication"), tr("You have been authenticated as a legitimate user."));
        }
    }
    settings.setValue(KEY_USER_TYPE, newUserType);
    settings.setValue(KEY_AUTH_PASSWORD, authPassword);
    settings.setValue(KEY_AUTH_PASSWORD_LEN, authPasswordLen);
}

void MainWindow::onAction_About() {
	QMessageBox::about(this, 
		"About viMarkdown", // タイトルバー
		
		"<p><big><b>viMarkdown</b></big> " + VER_STR + "</p>"
		"<p>The efficient visual Markdown editor"
		"<br>Copyright (C) 2025, 2026 by N.Tsuda"
		"<br>Powered by C++, <a href=\"https://www.qt.io/\">Qt " + QString::fromLatin1(qVersion()) + "</a>, "
		"<a href=\"https://github.com/cubicdaiya/dtl\">dtl</a>, "
		"<a href=\"https://github.com/sammycage/lunasvg\">LunaSVG</a>, "
		"and <a href=\"https://github.com/NanoMichael/MicroTeX\">MicroTeX</a></p>"
	);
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
    cal->clearDayInfo();
    const QString dirPath = QStringLiteral("%1/diary/%2/%3")
        .arg(defaultDiaryBaseDir())
        .arg(year, 4, 10, QChar('0'))
        .arg(month, 2, 10, QChar('0'));
    QDir dir(dirPath);
    if (!dir.exists()) return;

    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.md")}, QDir::Files);
    for (const QFileInfo &fi : files) {
        const QDate date = QDate::fromString(fi.baseName(), QStringLiteral("yyyyMMdd"));
        if (!date.isValid()) continue;
        QString content, errMsg;
        int enc = static_cast<int>(QStringConverter::Utf8);
        bool bom = false, crlf = false;
        if (!readTextFileWithMeta(fi.absoluteFilePath(), content, enc, bom, crlf, errMsg))
            continue;
        int nUndone = 0, nDone = 0;
        for (const QString &line : content.split(QChar('\n'))) {
            const QString t = line.trimmed();
            if (t.size() > 5
                && (t[0] == QChar('-') || t[0] == QChar('*') || t[0] == QChar('+'))
                && t[1] == QChar(' ') && t[2] == QChar('[') && t[4] == QChar(']')
                && (t[5] == QChar(' ') || t[5] == QChar('\t')))
            {
                if (t[3] == QChar(' '))
                    ++nUndone;
                else if (t[3] == QChar('x') || t[3] == QChar('X'))
                    ++nDone;
            }
        }
        DiaryDayInfo di;
        di.totalTodo = nUndone + nDone;
        di.openTodo = nUndone;
        cal->setDayInfo(date, di);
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
            int enc = static_cast<int>(QStringConverter::Utf8);
            bool bom = false, crlf = false;
            if (!readTextFileWithMeta(templatePath, content, enc, bom, crlf, errMsg)) {
                statusBar()->showMessage(
                    tr("Failed to read diary template (%1); using default template.").arg(errMsg), 5000);
            }
        }
        if (content.isEmpty())
            content = QStringLiteral("# {{yyyy-MM-dd}}\n\n## Todo\n- [ ] \n\n## Notes\n- \n\n");
        static const QRegularExpression reDate(QStringLiteral(R"(\{\{(.+?)\}\})"));
        qsizetype offset = 0;
        QRegularExpressionMatch m;
        while ((m = reDate.match(content, offset)).hasMatch()) {
            const QString repl = date.toString(m.captured(1));
            const qsizetype start = m.capturedStart(0);
            content.replace(start, m.capturedLength(0), repl);
            offset = start + repl.size();
        }
        QSaveFile f(filePath);
        f.setDirectWriteFallback(true);
        if (!f.open(QIODevice::WriteOnly)) {
            QMessageBox::warning(this, tr("Save Error"),
                tr("Could not create diary file:\n%1\n\n%2").arg(filePath, f.errorString()));
            return;
        }
        QTextStream out(&f);
        out.setEncoding(QStringConverter::Utf8);
        out.setGenerateByteOrderMark(false);
#ifdef Q_OS_WIN
        content.replace(QChar('\n'), QStringLiteral("\r\n"));
#endif
        out << content;
        out.flush();
        if (out.status() != QTextStream::Ok || !f.commit()) {
            QMessageBox::warning(this, tr("Save Error"),
                tr("Could not create diary file:\n%1\n\n%2").arg(filePath, f.errorString()));
            return;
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
        filters << QStringLiteral("*.md") << QStringLiteral("*.markdown");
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

void MainWindow::onAction_Language()
{
    LangDialog dlg(this);
    dlg.exec();
}

void MainWindow::onSlideShow(bool fromCurrent)
{
    TextEdit *edit = currentTextEdit();
    if (!edit)
        return;
    const QString md = edit->toPlainText();
    const int curLine = edit->document()->lineMgr().lineAtPos(edit->textCursor().position());
    QUrl baseUrl;
    if (MarkdownPreviewQ *prev = currentPreviewEdit(); prev && prev->document())
        baseUrl = prev->document()->baseUrl();

    const ThemeColors &tc = activeColors();
    auto *slide = new SlideShow(this);
    slide->setHeadingStyle(m_headingStyle, false);
    slide->setSlidesFromMarkdown(
        md,
        curLine,
        fromCurrent,
        baseUrl,
        m_previewFontFamily,
        tc.tableHeader,
        tc.tableZebra1,
        tc.tableZebra2,
        tc.codeBlockBg,
        tc.quoteBg);
    slide->startPresentation();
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

