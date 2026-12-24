#pragma once

#include "MarkdownPreviewQ.h"
#include "LineMgr.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextFormat>
#include <QUrl>
#include <QVector>

class QPainter;
class QTextCursor;
class QTextDocument;
class ViewLineMgr;

namespace mdpreview {

constexpr int kBlockNormal = 0;
constexpr int kBlockQuote = 1;
constexpr int kBlockCode = 2;
constexpr int kBlockCheckbox = 3;
constexpr int kMaxInlineDepth = 64;
constexpr int kPropBoxRounded = QTextFormat::UserProperty + 101;
constexpr int kPropKeepWithNextBreak = QTextFormat::UserProperty + 102;
constexpr int kPropFootnoteNumber = QTextFormat::UserProperty + 103;
constexpr int kPropFootnoteText = QTextFormat::UserProperty + 104;
constexpr int kPropFootnoteBlock = QTextFormat::UserProperty + 105;
constexpr int kPropFootnotePageBreak = QTextFormat::UserProperty + 106;
constexpr int kPropBoxFootnotes = QTextFormat::UserProperty + 107;
constexpr int kPropHrPageBreak = QTextFormat::UserProperty + 108;
constexpr int kPropHrOrigTopMargin = QTextFormat::UserProperty + 109;
constexpr int kPropHorizontalRule = QTextFormat::UserProperty + 110;
constexpr int kPropLastPageOrigBottomMargin = QTextFormat::UserProperty + 111;
constexpr int kPropImgWidthSpec = QTextFormat::UserProperty + 112;
constexpr int kPropImgHeightSpec = QTextFormat::UserProperty + 113;
constexpr int kPropTableCaption = QTextFormat::UserProperty + 114;
constexpr int kPropHeadingBarWidth = QTextFormat::UserProperty + 115;
constexpr int kPropHeadingBarColor = QTextFormat::UserProperty + 116;
constexpr int kPropHeadingSeparator = QTextFormat::UserProperty + 117;
constexpr int kPropBoxBgColor = QTextFormat::UserProperty + 118;
constexpr int kPropBoxSrcLine = QTextFormat::UserProperty + 119;
constexpr qreal kHeadingBarGap = 8.0;
constexpr qreal kBoxBorderWidth = 1.5;
constexpr qreal kBoxRoundRadius = 8.0;

struct FootnoteEntry {
	int number = 0;
	QString text;
};

struct DivStyle {
	QString id;
	QStringList classes;
	bool hasAlign = false;
	Qt::Alignment align = Qt::AlignLeft;
	QColor color;
	QColor bgColor;
	QString fontFamily;
	qreal fontSizePt = 0.0;
	bool hasBold = false;
	bool bold = false;
	bool hasItalic = false;
	bool italic = false;
	bool hasUnderline = false;
	bool underline = false;
	bool hasStrikeOut = false;
	bool strikeOut = false;
	qreal marginLeft = -1.0;
	QString widthSpec;
	QString heightSpec;
};

struct CssRule {
	QString selector;
	QString declarations;
};

struct BoxOptions {
	bool horizontal = false;
	bool arrow = false;
	bool biArrow = false;
	bool rounded = false;
	Qt::Alignment align = Qt::AlignLeft;
	QColor bgColor;
	QColor textColor;
};

enum class CodeLang {
	None = 0,
	Cpp,
	Java,
	JavaScript,
	TypeScript,
	Python,
};

struct ParseState {
	int activeListIndent = 0;
	int listNum = 0;
	bool inQuote = false;
	bool inCodeBlock = false;
	bool codeHasLines = false;
	CodeLang codeLang = CodeLang::None;
	bool codeInBlockComment = false;
	bool inHtmlComment = false;
	bool sawHtmlComment = false;
	bool inStyleBlock = false;
	bool styleIsFence = false;
	bool sawStyle = false;
	QString styleBuf;
	QVector<CssRule> cssRules;
	QVector<DivStyle> divStack;
	bool sawDiv = false;
	bool sawMath = false;
	bool sawToc = false;
	int headingNumBaseLevel = 0;
	int headingNums[6] = {0, 0, 0, 0, 0, 0};
	bool sawHeadingNum = false;
	bool hasEmittedBlock = false;
	bool lastLineEmitted = false;
	bool pendingTableCaption = false;
	bool hasImages = false;
	qreal basePt = 10.0;
	qreal maxImgWidth = 0.0;
	qreal devicePixelRatio = 1.0;
	QColor textColor = QColor(Qt::black);
	QColor tableHeaderColor = QColor(0xE6, 0xF0, 0xFF);
	QColor tableZebraColor1 = QColor(0xFF, 0xFF, 0xFF);
	QColor tableZebraColor2 = QColor(0xFF, 0xFF, 0xE0);
	QColor codeBlockBgColor = QColor(0xF8, 0xF8, 0xF8);
	QColor quoteBgColor = QColor(0xF0, 0xF8, 0xFF);
	MarkdownPreview::HeadingStyle headingStyle = MarkdownPreview::HeadingStyle::defaults();
	bool isDarkTheme = false;
	QVector<FootnoteEntry> ownedFootnotes;
	QVector<FootnoteEntry> *externalFootnotes = nullptr;
	int ownedFootnoteCounter = 0;
	int *externalFootnoteCounter = nullptr;
	bool suppressInlineFootnotes = false;
	QSet<int> *footnoteSrcLines = nullptr;
	QSet<QUrl> *dynamicResources = nullptr;
	QVector<FootnoteEntry> *footnotes() { return externalFootnotes ? externalFootnotes : &ownedFootnotes; }
	int *footnoteCounter() { return externalFootnoteCounter ? externalFootnoteCounter : &ownedFootnoteCounter; }
};

QSizeF computeImageTargetSize(const QSizeF &origSz, qreal maxW, const QString &widthSpec, const QString &heightSpec);

void insertInlineFormatted(
	QTextCursor &cursor,
	const QString &text,
	const QTextCharFormat &baseFmt,
	qreal basePt,
	qreal maxImgWidth,
	bool *outHasImages = nullptr,
	int srcBasePos = -1,
	QVector<MarkdownPreviewQ::SyncSpan> *spans = nullptr,
	int depth = 0,
	QVector<FootnoteEntry> *footnotes = nullptr,
	int *footnoteCounter = nullptr,
	const QVector<CssRule> *cssRules = nullptr,
	qreal devicePixelRatio = 1.0,
	QSet<QUrl> *dynamicResources = nullptr,
	const QColor &defaultTextColor = QColor(Qt::black));

int parseHeading(const QString &line, QString &outText);
bool stripAutoHeadingPrefix(const QString &headingText, QString &outRest, int *outPrefixLen = nullptr);
bool parseCheckbox(const QString &line, int &outIndent, bool &outChecked, QString &outText);
bool parseBoxLine(const QString &line, int &outIndent, BoxOptions &outOpt, QString &outText, int *outTextCol = nullptr);
bool isKeisenFence(const QString &line);
QImage renderKeisenBlockImage(const QString &fenceLine, const QStringList &lines, qreal basePt, int *outLineHeight = nullptr, QVector<QVector<int>> *outLineCharX = nullptr);

void finishBlockMarginIfNeeded(QTextCursor &cursor, int expectedState);
void flushFootnotesIfNeeded(QTextCursor &cursor, ParseState &st);

LineMgr::LineType parseAndAppendLine(
	QTextCursor &cursor,
	const QString &rawLine,
	ParseState &st,
	int srcLine = -1,
	int lineStartPos = -1,
	QVector<MarkdownPreviewQ::SyncSpan> *spans = nullptr);

int appendMarkdownLinesRange(
	QTextCursor &cursor,
	const QStringList &lines,
	const QVector<int> &lineStarts,
	int startLn,
	int stopLn,
	ParseState &st,
	ViewLineMgr *mgr,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	QVector<MarkdownPreviewQ::SyncSpan> &syncSpans,
	QVector<MarkdownPreviewQ::KeisenBlockInfo> *keisenBlocks = nullptr,
	QVector<MarkdownPreviewQ::BoxBlockInfo> *boxBlocks = nullptr);

void updateTableCaptionAlignments(QTextDocument *doc);

void drawCustomBlockDecorations(
	QPainter &p,
	QTextDocument *doc,
	const QPointF &offset,
	const QRectF &clipRect,
	const QColor &quoteBg,
	const QColor &codeBg,
	QTextBlock startBlock = QTextBlock(),
	bool drawRoundedBoxes = false);

} // namespace mdpreview
