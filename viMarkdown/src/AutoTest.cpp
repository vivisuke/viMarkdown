#include <algorithm>
#include <vector>
#include <QCoreApplication>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QTextBlock>
#include <QLabel>
#include <QLineEdit>
#include <QTextTable>
#include <QRegularExpression>
#include <QStatusBar>
#include <QElapsedTimer>
#include "ver.h"
#include "MainWindow.h"
#include "DocWidget.h"
#include "MarkdownEditor.h"
#include "MarkdownPreview.h"
#include "diff.h"

using namespace std;

extern Global g;
extern ViStatus gvi;

uchar blockType(const QTextBlock &block);
void setBlockType(QTextBlock block, uchar type);
bool isDummyLine(MarkdownEditor* editor, const QTextBlock &block);
int getDiff(MarkdownEditor* editor, const QTextBlock &block);

QChar g_flag_char[] = {
	u'v',	//	PCF_VISIBLE = 0,	// プレビューに表示される
	u'!',	//	PCF_IMAGE_BEGIN,	//	最初の '!' 位置
	u'.',	//	PCF_NOT_VISIBLE,	//	以下以外で非表示
	u'-',	//	PCF_COMMENTED,		//	コメントアウトされた文字
	u'E',	//	PCF_ESCAPE,			//	エスケープ文字
	u'H',	//	PCF_HEADING,		//	タイトル・見出し行
	u'L',	//	PCF_LIST_MARK,		// "- " などリストマーカー
	u'N',	//	PCF_NUM_LIST,		//	"1. " 連番
	u'Q',	//	PCF_QUOTE,
	u'K',	//	PCF_LINK,
	u'I',	//	PCF_IMAGE,
	u'C',	//	PCF_CODE,			// ```
	u'S',	//	PCF_CSV,
	u'T',	//	PCF_TABLE,			//	マークダウン表要素
	u',',	//	PCF_CELL_SEPARATOR,	//	表区切り文字
	u'k',	//	PCF_KEISEN,
	u'G',	//	PCF_SVG,
	u'=',	//	PCF_EMPHASIZED,		//	ボールド、イタリック等
};
enum {
	TEST_CHAR_FLAGS = 1,
	TEST_CONTEXT_AT = 2,
	TEST_LINE_CRSP = 4,			//	対応行テキストチェック
	TEST_EtoP_CUR_SYNC = 8,		//	対応行カーソル位置同期チェック
	TEST_PtoE_CUR_SYNC = 16,	//	対応行カーソル位置同期チェック
	//TEST_ALL = TEST_CHAR_FLAGS|TEST_LINE_CRSP /*|TEST_EtoP_CUR_SYNC*/ |TEST_PtoE_CUR_SYNC,
	TEST_ALL = TEST_CHAR_FLAGS|TEST_LINE_CRSP |TEST_EtoP_CUR_SYNC |TEST_PtoE_CUR_SYNC,
};

const QString QA_MD_TEXT_2 =
#if 0
	"```CSV\n"	//	CSVブロック開始
	"abc, xy, z123\n"
	"id, , h3\n"
	"id, h*h*h2, **h3**\n"
	"69, \"hasshi\", h\\*o\\*ge\n"
	",,\n"
	"\"\",\"\",\n"	//	途中のセルが ""
	",,\"\"\n"	//	最後のセルが ""
	"```\n"		//	CSVブロック終了
	"text\n"
	//"```CSV\n"
	//",,,\n"
	//"```\n"
	//"1. item1\n"
	//"1. *italic*\n"
	//"\n"
	//"![v](url)\n"	//	画像
	//"\n"
#endif
#if 0
	"<!-- comment -->\n"
	"# title\n"
	"hoge<!-- -->\n"
	"<!-- -->fuga\n"
	"text\n"
#endif
	//"\\> quote-5\n"
	//"item2**bold**\n"
	//"- item2**bold**\n"
	//"fuga\\hoge\n"
#if 0
	"- item1\n"
	"  hoge fuga\n"
	"  abc xyzzzzy\n"
	"\n"
	//"\\- item3\n"
#endif
#if 0
	"```CSV\n"	//	CSVブロック開始
	"id, hhh2, h3\n"
	"69, ""hasshi"", hoge\n"
	"```\n"		//	CSVブロック終了
	"\n"
	"text\n"
#endif
#if 0
	"|he**ad**er|h|\n"
	"|-|-|\n"
	"|3|1415|\n"
	"|f\\*o\\*o|bar|\n"
	"\n"
	"text\n"
	"\n"
#endif
#if 1
	"TEST\n"
	"<!-- comment -->\n"
	"# title\n"
	"# ti**tl**e\n"
	"hoge<!-- -->\n"
	"<!-- -->fuga\n"
	"text\n"
	" text\n"
	"text \n"
	"あいう**えお**かき\n"
	"あ [v](url) い\n"
	"abc \\xyzzz\n"		//	x はエスケープされず \x と表示される
	"a\\\\b\n"
	"hoge*fuga*foo\n"
	"hoge\\*fuga\\*foo\n"
	"hoge**fuga**foo\n"
	"hoge**fuga** **fuga**\n"
	"hoge***fuga***foo\n"
	"hoge~~fuga~~foo\n"
	"abc **def**\n"
	"h'a\\*bc*xyz*abc'x\n"
	"[v](url)\n"	//	リンク
	"x[v](url)y\n"	//	リンク
	"x[*v*](url)y\n"
	"![v](url)\n"	//	画像
	"x![v](url)y\n"	//	画像
	"x![v](url)y![v](url)z\n"	//	画像が複数
	"x![v](url)![v](url)z\n"	//	画像が連続
#if 1
	"## list\n"
	"text\n"
	"- item1\n"
	"  - item1.2\n"
	"- item2**bold**\n"
	"- item3\n"
	"hoge fuga\n"
	"xyz\n"
	"\n"
	"\\- item3\n"
	"\n"
	"1. item1\n"
	"1. *italic*\n"
	"1. item3\n"
	"1. **bold** *italic* ~~strike~~\n"
	"1. [link](url)\n"
	"10. item10\n"
	"\n"
	"\\1. item\n"
	"\n"
	"- [ ] checkbox\n"
	"- [x] checkbox\n"
	"- [ ] checkbox\n"
	"\n"
	"\\- [ ] checkbox\n"
	"\n"
	"text\n"
	"> quote-1\n"
	"> q*uot*e-2\n"
	"> quote-3\n"
	"> quote-4\n"
	"\n"
	"\\> quote-5\n"
	"## block\n"
	"text\n"
	"```\n"		//	コードブロック開始
	"int main() { return 0; }\n"
	"```\n"		//	コードブロック終了
	"text\n"
	"```keisen\n"	//	罫線ブロック開始
	"┌───┐\n"
	"│      │\n"
	"└───┘\n"
	"```\n"		//	罫線ブロック終了
	"text\n"
	"```SVG\n"	//	SVGブロック開始
	"<svg width='200' height='100'>\n"
	"  <rect x='10' y='10' width='180' height='80' rx='5' fill='green' />\n"
	"  <circle cx='100' cy='50' r='35' fill='yellow' />\n"
	"</svg>\n"
	"```\n"		//	SVGブロック終了
	"text\n"
#if 1
	"## table\n"
	"```CSV\n"	//	CSVブロック開始
	"abc, xy, z123\n"
	"id, , h3\n"
	"id, h*h*h2, **h3**\n"
	"69, \"hasshi\", h\\*o\\*ge\n"
	",,\n"
	"\"\",\"\",\n"	//	途中のセルが ""
	",,\"\"\n"	//	最後のセルが ""
	"\"a,b\", c, d\n"
	"\"**h**\", x, y\n"
	"```\n"		//	CSVブロック終了
	"text\n"
#endif
#if 1
	"|he**ad**er|h|\n"
	"|-|-|\n"
	"|3|1415|\n"
	"| a |xyz|\n"
	"|a|\\[xyz\\]|\n"
	"|f\\*o\\*o|bar|\n"
	"|a|[v](url)|\n"
	"|![v](url)|b|\n"
#endif
	"text\n"
#endif
#endif
	"\n"
	"";
//const short CODE_IMAGE = 0xfffc;		//	プレビュー：画像アイコン
int g_tested_count = 0;
int g_failed_count = 0;
QString g_result;
bool MainWindow::ASSERT(bool actual, int ln) {
	++g_tested_count;
	if( actual ) return true;
	++g_failed_count;
	do_output(QString("%1: true expected. but false\n").arg(ln+1));
	return false;
}
//	undone: テンプレート関数化
bool MainWindow::ASSERT_EQ(bool expected, bool actual, int ln) {
	++g_tested_count;
	if( actual == expected ) return true;
	++g_failed_count;
	do_output(QString("%1: %2 expected. but %3\n").arg(ln+1).arg(expected ? "true" : "false").arg(actual ? "true" : "false"));
	return false;
}
bool MainWindow::ASSERT_EQ(int expected, int actual, int ln) {
	++g_tested_count;
	if( actual == expected ) return true;
	++g_failed_count;
	do_output(QString("%1: %2 expected. but %3\n").arg(ln+1).arg(expected).arg(actual));
	return false;
}
bool MainWindow::ASSERT_EQ(int expected, int actual, int ln, QChar ch, int ix, int type) {
	++g_tested_count;
	if( actual == expected ) return true;
	++g_failed_count;
	if( type == TEST_EtoP_CUR_SYNC )
		do_output(QString("%1: E [%2] '%3' -> P ix: %4 expected. but %5\n").arg(ln+1).arg(ix).arg(ch).arg(expected).arg(actual));
	else
		do_output(QString("%1: P [%2] '%3' -> E ix: %4 expected. but %5\n").arg(ln+1).arg(ix).arg(ch).arg(expected).arg(actual));
	return false;
}
bool MainWindow::ASSERT_EQ(const QChar expected, const QChar actual, int ln) {
	++g_tested_count;
	if( actual == expected ) return true;
	++g_failed_count;
	do_output(QString("%1: '%2' expected. but '%3'\n").arg(ln+1).arg(expected).arg(actual));
	return false;
}
bool MainWindow::ASSERT_EQ(const QString &expected, const QString &actual, int ln) {
	++g_tested_count;
	if( actual == expected ) return true;
	++g_failed_count;
	do_output(QString("%1: '%2' expected. but '%3'\n").arg(ln+1).arg(expected).arg(actual));
	return false;
}
bool isCommentOuted(const BlockData* data) {
	if( data->m_charFlags.isEmpty() ) return false;			//	空行
	for(int i = 0; i < data->m_charFlags.size(); ++i) {
		if( data->m_charFlags[i] != PCF_COMMENTED ) return false;		//	表示文字があった
	}
	return true;
}
//enum { PATH_1 = 1, PATH_2, PATH_3, };
void MainWindow::onAction_Test() {
}
void MainWindow::onAction_TestCharFlags() {
	do_test(TEST_CHAR_FLAGS);
}
void MainWindow::onAction_TestContextAt() {
	do_test(TEST_CONTEXT_AT);
}
void MainWindow::onAction_TestLineCrsp() {
	do_test(TEST_LINE_CRSP);
}
void MainWindow::onAction_TestEtoPCurSync() {
	do_test(TEST_EtoP_CUR_SYNC);
}
void MainWindow::onAction_TestAll() {
	do_test(TEST_ALL);
}

void MainWindow::do_test(int type) {
	addTab(QString("QA-%1").arg(++m_QA_tab_number));
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	int total_tested = 0;
	int total_failed = 0;
	do_output("\n# Test Result:\n\n");
	if( (type & TEST_CHAR_FLAGS) != 0 ) {
		g_tested_count = 0;
		g_failed_count = 0;
		test_charFlags(docWidget);			//	m_charFlags[] テスト
		do_output(QString("\nTest char flags: %1 failed / %2 tested.\n\n").arg(g_failed_count).arg(g_tested_count));
		total_tested += g_tested_count;
		total_failed += g_failed_count;
	}
	if( (type & TEST_CONTEXT_AT) != 0 ) {
		g_tested_count = 0;
		g_failed_count = 0;
		test_contextAt(docWidget);			//	MarkdownEditor::contextAt テスト
		do_output(QString("\nTest MarkdownEditor::contextAt: %1 failed / %2 tested.\n\n").arg(g_failed_count).arg(g_tested_count));
		total_tested += g_tested_count;
		total_failed += g_failed_count;
	}
	if( (type & (TEST_LINE_CRSP | TEST_EtoP_CUR_SYNC | TEST_PtoE_CUR_SYNC)) != 0 ) {
		docWidget->m_editor->setPlainText(QA_MD_TEXT_2);
	}
	if( (type & TEST_LINE_CRSP) != 0 ) {
		g_tested_count = 0;
		g_failed_count = 0;
		do_test(docWidget, TEST_LINE_CRSP);
		do_output(QString("\nTest Line Corresponding: %1 failed / %2 tested.\n\n").arg(g_failed_count).arg(g_tested_count));
		total_tested += g_tested_count;
		total_failed += g_failed_count;
	}
	if( (type & TEST_EtoP_CUR_SYNC) != 0 ) {
		g_tested_count = 0;
		g_failed_count = 0;
		do_test(docWidget, TEST_EtoP_CUR_SYNC);		//	EtoP 行内表示文字一致テスト
		//g_tested_count -= n_testted;	//	重複数分
		//g_failed_count -= n_failed;
		do_output(QString("\nTest EtoP CurSync: %1 failed / %2 tested.\n\n").arg(g_failed_count).arg(g_tested_count));
		total_tested += g_tested_count;
		total_failed += g_failed_count;
	}
	if( (type & TEST_PtoE_CUR_SYNC) != 0 ) {
		docWidget->m_preview->setFocus();
		g_tested_count = 0;
		g_failed_count = 0;
		do_test(docWidget, TEST_PtoE_CUR_SYNC);		//	PtoE 行内表示文字一致テスト
		//g_tested_count -= n_testted;	//	重複数分
		//g_failed_count -= n_failed;
		do_output(QString("\nTest PtoE CurSync: %1 failed / %2 tested.\n\n").arg(g_failed_count).arg(g_tested_count));
		total_tested += g_tested_count;
		total_failed += g_failed_count;
	}
	//do_test(docWidget, PATH_3);		//	PtoE 行内表示文字一致テスト
	//QString mess = QString("Total: %1 failed / %2 tested. (Fail:%3%)")
	//				.arg(total_failed).arg(total_tested).arg(total_failed*100.0/total_tested, 0, 'f', 1);
	const double successRate = total_tested > 0 ? (100.0 - total_failed * 100.0 / total_tested) : 0.0;
	QString mess = QString("\nTotal: %1 failed / %2 tested. (Success:%3%)")
					.arg(total_failed).arg(total_tested).arg(successRate, 0, 'f', 1);
	statusBar()->showMessage(mess);
	//g_result += mess;
	do_output(mess);
#if 0
	qDebug() << "test result:\n" << g_result;
	QTextCursor cursor = docWidget->m_editor->textCursor();
	cursor.movePosition(QTextCursor::End);
	cursor.insertText(g_result);
#endif
}
void MainWindow::do_test(DocWidget *docWidget, int type) {
	QTextBlock block1 = docWidget->m_editor->document()->firstBlock();
	QTextBlock block2 = docWidget->m_preview->document()->firstBlock();
	//bool inTable = false;
	QStringList listStrings;
	int prevLen = 0;
	while( block1.isValid() && block2.isValid() ) {
		QCoreApplication::processEvents();		//	溜まっているイベント処理
#if 0
		while( blockType(block2) == BT_TABLE ) {		//	テーブル前後ダミーブロックはスキップ
			block2 = block2.next();
		}
		if (!block2.isValid()) break;
#endif
		if( !ASSERT(block2.isValid(), block1.blockNumber()) )
			break;
		if( isCommentOuted(getBlockData(block1)) ) {		//	（非空行で、）１行全てコメントアウトされている場合はスキップ
			block1 = block1.next();
			continue;
		}
		std::vector<char> tableAlign;
		if( isTableHyphenLine(block1.text(), tableAlign) ) {		//	GFM表のハイフン行はスキップ
			block1 = block1.next();
			continue;
		}
		//if( blockType(block1) == BT_TABLE && blockType(block2) != BT_TABLE )		//	block2 には何故かダミー？がある
		//	block2 = block2.next();
		ASSERT(block2.isValid(), block1.blockNumber());
		while( block1.isValid() && (blockType(block1) == BT_CODE_BLOCK || blockType(block1) == BT_CODE_BLOCK_END) &&
			block1.text().startsWith("```") )
		{
			block1 = block1.next();
		}
		if( !block1.isValid() ) break;
		if( blockType(block1) == BT_KEISEN_BEGIN || blockType(block1) == BT_KEISEN_BLOCK ) {
			while( block1.isValid() && (blockType(block1) == BT_KEISEN_BEGIN || blockType(block1) == BT_KEISEN_BLOCK) )
				block1 = block1.next();
			block2 = block2.next();
			continue;
		}
		if( blockType(block1) == BT_SVG_BEGIN || blockType(block1) == BT_SVG_BLOCK ) {
			while( block1.isValid() && (blockType(block1) == BT_SVG_BEGIN || blockType(block1) == BT_SVG_BLOCK) )
				block1 = block1.next();
			block2 = block2.next();
			continue;
		}
		while( block1.isValid() && /*blockType(block1) == BT_KEISEN_BLOCK &&*/ block1.text().startsWith("```") ) {
			block1 = block1.next();
		}
		if( !block1.isValid() ) break;
#if 0
		if( blockType(block1) == BT_TABLE) {
			if( !inTable ) {
				block2 = block2.next();		//	GFMテーブル最初はテーブル全体のためのブロックなのでスキップ
			}
			inTable = true;
		} else {
			if( inTable ) {
				block2 = block2.next();		//	GFMテーブル最後もスキップ
			}
			inTable = false;
		}
#endif
		while( block2.isValid() && blockType(block2) == BT_TABLE ) {		//	テーブル前後ダミーブロックはスキップ
			block2 = block2.next();
		}
		if( !block2.isValid() ) break;
		qDebug() << "block1: " << block1.blockNumber() << ", block2: " << block2.blockNumber();
		qDebug() << "charAt(block2) = " << docWidget->m_preview->document()->characterAt(block2.position());
		QString buf1 = block1.text();
		QString buf2 = block2.text();
		int offset = 0;
		if( listStrings.isEmpty() && blockType(block2) == BT_LIST ) {
			listStrings = buf2.split(QChar(LINE_SEPARATOR));
			//if( listStrings.size() > 1 )	//	継続行がある場合
			//	offset = strlen("- ");
			prevLen = 0;
		}
		if( !listStrings.isEmpty() )
			buf2 = listStrings.front();
		int lineStartPos = block2.position();		//	行先頭位置
		QTextTable *table = QTextCursor(block2).currentTable();
		if( table != nullptr ) {	//	CSV・GFM テーブル中の場合
			bool tableValid = true;
			for(int i = 0; i < table->columns() - 1; ++i) {
				block2 = block2.next();
				if( !ASSERT(block2.isValid(), block1.blockNumber()) ) {
					tableValid = false;
					break;
				}
				buf2 += " " + block2.text().trimmed();		//	セル文字列は半角空白区切り
			}
			if( !tableValid )
				break;
		}
		BlockData *data = getBlockData(block1);
		if( ASSERT(data != nullptr, block1.blockNumber()) &&
			ASSERT_EQ((int)data->m_charFlags.size(), (int)buf1.size(), block1.blockNumber()) )
		{
			int k = 0;
			for(int i = 0; i < data->m_charFlags.size(); ++i) {		//	buf1: 非表示部分を削除
				if( data->m_charFlags[i] == PCF_VISIBLE ) {
					buf1[k++] = buf1[i];
				} else if(data->m_charFlags[i] == PCF_CELL_SEPARATOR) {
					buf1[k++] = u' ';
				}
			}
			buf1.resize(k);
			buf2.remove(QChar(CODE_IMAGE));
			static QRegularExpression allspc("^ +$");
			if( !allspc.match(buf1).hasMatch() ) {	//	空白以外を含んでいる
				if( table != nullptr ) {
					//	テーブル行：buf1 の空白はセル区切り由来のみ。先頭の空セル分の空白は buf2 の連結空白と対応するため、末尾の区切り分だけを落とす
					if( buf1.endsWith(u' ') )
						buf1.chop(1);
				} else
					buf1 = buf1.trimmed();
			}
			ASSERT_EQ( buf1, buf2, block1.blockNumber());
		//if( ASSERT_EQ( buf1.trimmed(), buf2, block1.blockNumber()) )	//	表示テキストが一致した場合
		{
			if( type == TEST_EtoP_CUR_SYNC ) {
				//	エディタ → プレビュー カーソル同期テスト
				//	期待値はプレビュー表示上の要素（表示文字・セル区切り・画像）単位で数える。
				//	非表示文字の位置は、直前が表示要素ならその直後、そうでなければ次の表示要素の位置とする。
				//	テーブル行では、実測値をセル文字列を半角空白で連結した行内カラムに換算して比較する。
				QTextDocument *document = docWidget->m_editor->document();
				QTextCursor cursor(block1);
				const BlockData *data = getBlockData(block1);
				const int n = block1.text().size();
				QVector<int> elemPref(n + 1, 0);	//	elemPref[i]: 先頭から i 文字目までに含まれる表示要素数
				bool hasVisible = false;
				for(int j = 0; j < n; ++j) {
					int f = data->m_charFlags[j];
					if( f == PCF_VISIBLE ) hasVisible = true;
					elemPref[j+1] = elemPref[j] + (f == PCF_VISIBLE || f == PCF_CELL_SEPARATOR || f == PCF_IMAGE_BEGIN ? 1 : 0);
				}
				for(int i = 0; i < n; ++i) {
					int k1;			//	k1: 期待されるカーソル位置
					if( table != nullptr && !hasVisible )
						k1 = i == 0 ? 0 : (int)buf2.size();	//	表示文字が無いテーブル行（空セルのみ）は、先頭以外は行末に集約される
					else if( i == 0 )
						k1 = 0;
					else if( data->m_charFlags[i-1] == PCF_VISIBLE || data->m_charFlags[i-1] == PCF_CELL_SEPARATOR || data->m_charFlags[i-1] == PCF_IMAGE_BEGIN )
						k1 = elemPref[i];
					else {
						int m = i;
						while( m < n && data->m_charFlags[m] != PCF_VISIBLE && data->m_charFlags[m] != PCF_CELL_SEPARATOR && data->m_charFlags[m] != PCF_IMAGE_BEGIN )
							++m;
						if( m < n && data->m_charFlags[i] == PCF_CELL_SEPARATOR && blockType(block1) == BT_TABLE )
							k1 = elemPref[i+1];	//	GFM表のセル区切りは次のセル先頭に同期する
						else if( m < n )
							k1 = elemPref[m];
						else
							k1 = elemPref[n];
					}
					docWidget->m_editor->setTextCursor(cursor);
					QTextCursor cur2 = docWidget->m_preview->textCursor();		//	プレビューカーソル
					int k2 = cur2.position() - cur2.block().position();			//	k2: プレビューカーソルカラム
					if( table != nullptr ) {	//	テーブル行では、前のセル分を加算して行内カラムに換算
						QTextBlock pb = docWidget->m_preview->document()->findBlock(lineStartPos);
						for(int c = 0; c < table->columns() && pb.isValid() && pb.blockNumber() != cur2.block().blockNumber(); ++c) {
							k2 += (int)pb.text().trimmed().size() + 1;
							pb = pb.next();
						}
					}
					QChar ch = document->characterAt(cursor.position());
					if( !ASSERT_EQ( k1, k2, block1.blockNumber(), ch, i, TEST_EtoP_CUR_SYNC ) ) {
						qDebug() << "ch = " << ch;
					}
					cursor.movePosition(QTextCursor::Right);
				}
			}
			if( type == TEST_PtoE_CUR_SYNC ) {
				//	プレビュー → エディタ カーソル同期テスト
				QTextDocument *document = docWidget->m_preview->document();
				//QTextCursor cur1(block1);		//	エディタカーソル
				QTextCursor cur2(block2);		//	プレビューカーソル
				cur2.setPosition(lineStartPos);
				//QTextCursor cur2 = docWidget->m_preview->textCursor();		//	プレビューカーソル
				const BlockData *data = getBlockData(block1);
				//int nvcnt = 0;	//	非表示文字数
				int k = 0;		//	エディタカーソルインデックス
				bool hasImage = false;		//	行内に画像があるか
				for(int j = 0; j < data->m_charFlags.size(); ++j)
					if( data->m_charFlags[j] == PCF_IMAGE || data->m_charFlags[j] == PCF_IMAGE_BEGIN ) hasImage = true;
				//	プレビュー行末がエディタ行末に対応するのは、通常行・番号リスト行（画像なし）のみ
				const bool lineEndIsLineEnd = (blockType(block1) == BT_DEFAULT || blockType(block1) == BT_NUMLIST) && !hasImage;
				for(int i = 0; i <= buf2.size(); ++i) {		//	１行分のテキストについてチェック
					docWidget->m_preview->setTextCursor(cur2);
					QCoreApplication::processEvents();		//	溜まっているイベント処理
					int k0 = k;
					while( k < data->m_charFlags.size() && data->m_charFlags[k] >= PCF_NOT_VISIBLE &&
						data->m_charFlags[k] != PCF_CELL_SEPARATOR )	//	次の表示文字を探す
					{
						++k;
					}
					QChar ch1 = k < block1.text().size() ? block1.text()[k] : u'\n';
					QTextCursor cur1 = docWidget->m_editor->textCursor();
					int k1 = cur1.position() - cur1.block().position();		//	実際のエディタカーソルインデックス
					QChar ch = document->characterAt(cur2.position());
					//	"** " の様な場合は、カーソルは "** " 先頭位置（k0）を期待
					//	ただしプレビュー行末位置（i == buf2.size()）はエディタ行末に対応する（末尾の非表示部分・空白を含む）
					int expected = (i == buf2.size() && k0 > 0 && lineEndIsLineEnd) ? (int)data->m_charFlags.size()+offset-prevLen
															: (ch1 == u' ' || ch1 == u'\n' ? k0 : k)+offset-prevLen;
					if( blockType(block1) == BT_CSV_BLOCK && k > k0 ) {
						//	空セルの先頭では、非表示部分だけからなるフィールドの開始位置（引用符付きの場合は引用符の内側）を期待する
						bool atSep = k < data->m_charFlags.size() && data->m_charFlags[k] == PCF_CELL_SEPARATOR;
						bool atEnd = k >= data->m_charFlags.size();
						if( atSep || atEnd ) {
							bool allSpc = true, allCsvQ = true;
							for(int j = k0; j < k; ++j) {
								if( block1.text()[j] != u' ' ) allSpc = false;
								if( block1.text()[j] != u'"' || data->m_charFlags[j] != PCF_CSV ) allCsvQ = false;
							}
							if( atSep && allSpc )
								expected = k0+offset-prevLen;
							else if( (atSep || atEnd) && !(allCsvQ && k - k0 == 2) ) {
								//	フィールド末尾の非表示部分（閉じ引用符・強調マーカー等）は内容に含めず、内容末尾位置を期待する
								expected = k0+offset-prevLen;
							}
							else if( allCsvQ && k - k0 == 2 ) {
								expected = k0+1+offset-prevLen;
								if( atSep ) {
									//	引用符付き空セルが連続する場合、アプリは先行する空セルの数だけ後方に着地する
									int runStart = k0, nPrec = 0;
									while( runStart >= 3 && block1.text()[runStart-1] == u',' && data->m_charFlags[runStart-1] == PCF_CELL_SEPARATOR
										&& block1.text()[runStart-2] == u'"' && data->m_charFlags[runStart-2] == PCF_CSV
										&& block1.text()[runStart-3] == u'"' && data->m_charFlags[runStart-3] == PCF_CSV ) {
										runStart -= 3;
										++nPrec;
									}
									if( nPrec > 0 )
										expected = runStart+1+nPrec+offset-prevLen;
								}
							}
						}
					}
					if( blockType(block1) == BT_TABLE && k > k0 && k < block1.text().size() && block1.text()[k] == u'|' ) {
						//	セル末尾の空白はプレビューに現れないため、セル末尾位置では空白の手前を期待する
						bool allSpc = true;
						for(int j = k0; j < k; ++j)
							if( block1.text()[j] != u' ' ) allSpc = false;
						if( allSpc )
							expected = k0+offset-prevLen;
					}
					if( !ASSERT_EQ( expected, k1, block1.blockNumber() , ch, i, TEST_PtoE_CUR_SYNC) ) {
						qDebug() << "ch1 = " << ch1;
					}
					cur2.movePosition(QTextCursor::Right);		//	カーソル右移動
					++k;
				}
			}
		}
		}
		block1 = block1.next();
		if( !listStrings.isEmpty() ) {
			prevLen += listStrings.front().size() + 1;
			listStrings.pop_front();
		}
		if( listStrings.isEmpty() ) {
			prevLen = 0;
			block2 = block2.next();
		}
	}
	ASSERT( !block1.isValid() && !block2.isValid(),
		block1.isValid() ? block1.blockNumber() : (block2.isValid() ? block2.blockNumber() : 0) );	//	同行数のはず
}
const QStringList QA_TEXT_FLAGS = {
	"text",
	"vvvv",
	" text",
	"-vvvv",
	"text ",
	"vvvv-",
	"<!--text-->",
	"-----------",
	"xyz<!--text-->",
	"vvv-----------",
	"<!--text-->xyz",
	"-----------vvv",
	"![i](png)",
	"IIIIIIIII",
	"x![i](png)x",
	"vIIIIIIIIIv",
	"[i](url)",
	"KvKKKKKK",
	"x[i](url)x",
	"vKvKKKKKKv",
	"text",
	"vvvv",
	"*i*",
	"=v=",
	"\\*i\\*",
	"=vv=v",
	"**b**",
	"==v==",
	"*i* **b** ***bi*** ~~s~~",
	"=v= ==v== ===vv=== ==v==",
	"h`a\\*bc*xyz*abc`x",
	"v=vvvvvvvvvvvvv=v",
	"",
	"",
	"1. hoge",
	"NNNvvvv",
	"1. h*og*e",
	"NNNv=vv=v",
	"1. h**og**e",
	"NNNv==vv==v",
	"",
	"",
	"- text",
	"LLvvvv",
	"- t*ex*t",
	"LLv=vv=v",
	"- t**ex**t",
	"LLv==vv==v",
	"",
	"",
	"- [ ] text",
	"LLLLLLvvvv",
	"- [x] t*ex*t",
	"LLLLLLv=vv=v",
	"- [X] t**ex**t",
	"LLLLLLv==vv==v",
	"",
	"",
	"```",
	"CCC",
	"abcdef",
	"vvvvvv",
	"a*bcde*f",
	"vvvvvvvv",
	"```",
	"CCC",
	"",
	"",
	"```keisen",
	"KKKKKKKKK",
	"───",
	"vvv",
	"a*bcde*f",
	"vvvvvvvv",
	"───",
	"vvv",
	"```",
	"KKK",
	"",
	"",
#if 1
	"```CSV",
	"SSSSSS",
	"h1,  h22,  h3*33",
	"vvSSSvvvSSSvvvvv",
	"ID,  9,  h*o*ge",
	"vvSSSvSSSv=v=vv",
	"ID,  9,  h\\*o\\*ge",
	"vvSSSvSSSv-vv-vvv",
	",,",
	"SS",
	"```",
	"SSS",
	"",
	"",
#endif
	"hdr|hdr2",
	"vvvTvvvv",
	"---|---:",
	"TTTTTTTT",
	"hac*k|69",
	"vvvvvTvv",
	"h*a*ck|69",
	"v=v=vvTvv",
	"69|h*a*ck",
	"vvTv=v=vv",
	"69|h\\*a\\*ck",
	"vvTv-vv-vvv",
	" a |xyz",
	"-v--vvv",
	"",
	"",
};
#if 0
const QString QA_MD_TEXT_1 =
	"text\n"
	"*i*\n"
	"**b**\n"
	"*i* **b** ***bi*** ~~s~~\n"
	"\n"
	"1. hoge\n"
	"1. h*og*e\n"
	"\n";
const QStringList QA_MD_FLAGS = {
	"vvvv",
	"=v=",
	"==v==",
	"=v= ==v== ===vv=== ==v==",
	"",
	"LLLvvvv",
	"LLLv=vv=v",
	"",
};
#endif
void MainWindow::test_charFlags(DocWidget *docWidget) {
	QString buf;
	for(int i = 0; i < QA_TEXT_FLAGS.size(); i += 2 )
		buf += QA_TEXT_FLAGS[i] + "\n";
	docWidget->m_editor->setPlainText(buf);
	QTextBlock block1 = docWidget->m_editor->document()->firstBlock();
	for(int i = 1; i < QA_TEXT_FLAGS.size(); i += 2 ) {
		if( !block1.isValid() ) {
			ASSERT(false, i / 2);
			break;
		}
		QString buf1 = block1.text();
		QString flags = QA_TEXT_FLAGS[i];
		BlockData *data = getBlockData(block1);
		if( !ASSERT_EQ( (int)flags.size(), (int)data->m_charFlags.size(), block1.blockNumber() ) ) {
			block1 = block1.next();
			continue;
		}
		for(int j = 0; j < flags.size(); ++j) {
			++g_tested_count;
			if( (flags[j] == u'v' || flags[j] == u' ') && data->m_charFlags[j] != PCF_VISIBLE ||
				!(flags[j] == u'v' || flags[j] == u' ') && data->m_charFlags[j] == PCF_VISIBLE )
			{
				do_output(QString("%1: flags[%2] is NOT correct.\n").arg(block1.blockNumber()+1).arg(j));
				QString f = "m_charFlags[] = {";
				int len = f.size();
				for(int k = 0; k < flags.size(); ++k) {
					const int fc = static_cast<unsigned char>(data->m_charFlags[k]);
					f += (fc < static_cast<int>(std::size(g_flag_char))) ? g_flag_char[fc] : u'?';
				}
				do_output(f + "}\n");
				do_output(QString(len + j, QChar(0x00a0)) + "^\n");
				++g_failed_count;
			}
		}
		block1 = block1.next();
	}
}
const QStringList QA_CONTEXT_AT = {
	"# title",
	"text",
	"",
};
struct TestCaseContextAt {
	int		m_position;
	QChar	m_anchorChar;
	int		m_offset;
	int		m_nth;
} g_testCaseContextAt[] = {
	{0, u't', 0, 1},	//	[#] title
	{1, u't', 0, 1},
	{2, u't', 0, 1},	//	# [t]itle
	{3, u'i', 0, 1},
	{4, u't', 0, 2},	//	# title		２つめの t
	{5, u'l', 0, 1},	//	# title
	{6, u'e', 0, 1},	//	# title
	{7, ETX, 0, 1},		//	# title
};
void MainWindow::test_contextAt(DocWidget *docWidget) {
	QString buf;
	for(int i = 0; i < QA_CONTEXT_AT.size(); ++i)
		buf += QA_CONTEXT_AT[i] + "\n";
	docWidget->m_editor->setPlainText(buf);
	QTextCursor cursor = docWidget->m_editor->textCursor();
	for(const auto &tc : g_testCaseContextAt) {
		cursor.setPosition(tc.m_position);
		PosContext pc = docWidget->m_editor->contextAt(tc.m_position);
		const int ln = cursor.block().blockNumber();
		ASSERT_EQ( tc.m_anchorChar, pc.m_anchorChar, ln );
		ASSERT_EQ( tc.m_offset, pc.m_offset, ln );
		ASSERT_EQ( tc.m_nth, pc.m_nth, ln );
	}
}
void MainWindow::onAction_DumpBlockUserData() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QTextBlock block = docWidget->m_editor->document()->firstBlock();
	if( !docWidget->m_diffMode ) {
		//QString txt = "\n# Dump charFlags[]\n\n```\n";
		do_output("\n# Dump charFlags[]\n\n");
		while( block.isValid() ) {
			do_output(QString::number((int)block.blockNumber()) + ": '" + block.text() + "' ");
			const BlockData* data = getBlockData(block);
			for(int i = 0; i < data->m_charFlags.size(); ++i) {
				//txt += QString::number((int)data->m_charFlags[i]) + u' ';
				do_output(QString::number((int)data->m_charFlags[i]) + u' ');
			}
			do_output("\n");
			block = block.next();
		}
	} else {
		do_output("\n# Dump editor userData\n\n");
		while( block.isValid() ) {
			do_output(QString::number((int)block.blockNumber()) + ": '" + block.text() + "' ");
			const DiffBlockUserData *userData = dynamic_cast<const DiffBlockUserData*>(block.userData());
			if( userData != nullptr ) {
				const QList<DiffRange> &ranges = userData->ranges;
				for(const auto &dr : ranges) {
					do_output(QString("(%1 %2) ").arg(dr.start).arg(dr.length));
				}
			}
			do_output("\n");
			block = block.next();
		}
		block = docWidget->m_diffview->document()->firstBlock();
		do_output("\n# Dump diffview userData\n\n");
		while( block.isValid() ) {
			do_output(QString::number((int)block.blockNumber()) + ": '" + block.text() + "' ");
			const DiffBlockUserData *userData = dynamic_cast<const DiffBlockUserData*>(block.userData());
			if( userData != nullptr ) {
				const QList<DiffRange> &ranges = userData->ranges;
				for(const auto &dr : ranges) {
					do_output(QString("(%1 %2) ").arg(dr.start).arg(dr.length));
				}
			}
			do_output("\n");
			block = block.next();
		}
	}
	//txt += "```\n";
	//QTextCursor cursor = docWidget->m_editor->textCursor();
	//cursor.movePosition(QTextCursor::End);
	//cursor.insertText(txt);
	//docWidget->m_editor->setTextCursor(cursor);
}
void MainWindow::onAction_DumpBlockUserStates() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	//QString txt = "\n## userStates of Editor Blocks\n\n```\n";
	do_output("\n## userStates of Editor Blocks\n\n");
	QTextBlock block = docWidget->m_editor->document()->firstBlock();
	while( block.isValid() ) {
		do_output(QString("%1: 0x%2 '%3'\n").arg(block.blockNumber()+1).arg((unsigned int)block.userState(), 4, 16, QChar('0')).arg(block.text()));
		block = block.next();
	}
	//txt += "```\n";
	//txt += "\n## userStates of Preview Blocks\n\n```\n";
	if( !docWidget->m_diffMode && docWidget->m_docType == DocType::Markdown ) {
		do_output("\n## userStates of Preview Blocks\n\n");
		block = docWidget->m_preview->document()->firstBlock();
		while( block.isValid() ) {
			do_output(QString("%1: 0x%2 '%3'\n").arg(block.blockNumber()+1).arg((unsigned int)block.userState(), 4, 16, QChar('0')).arg(block.text()));
			block = block.next();
		}
	}
	if( docWidget->m_diffMode ) {
		do_output("\n## userStates of Diffview Blocks\n\n");
		QTextBlock block = docWidget->m_diffview->document()->firstBlock();
		while( block.isValid() ) {
			do_output(QString("%1: 0x%2 '%3'\n").arg(block.blockNumber()+1).arg((unsigned int)block.userState(), 4, 16, QChar('0')).arg(block.text()));
			block = block.next();
		}
	}
	//txt += "```\n";

	//QTextCursor cursor = docWidget->m_editor->textCursor();
	//cursor.movePosition(QTextCursor::End);
	//cursor.insertText(txt);
	//docWidget->m_editor->setTextCursor(cursor);
	do_output("\n");
	if( docWidget->m_diffMode ) {
		auto vbn = docWidget->m_editor->diffBlockNumbers();
		auto flg = docWidget->m_editor->diffFlags();
		for(int i = 0; i != vbn.size(); ++i) {
			do_output(QString("%1:%2 %3\n").arg(i).arg(vbn[i], 2).arg((int)flg[i]));
		}
		vbn = docWidget->m_diffview->diffBlockNumbers();
		flg = docWidget->m_diffview->diffFlags();
		for(int i = 0; i != vbn.size(); ++i) {
			do_output(QString("%1:%2 %3\n").arg(i).arg(vbn[i], 2).arg((int)flg[i]));
		}
	}
}
void MainWindow::onAction_DumpHeaderBlocks() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	do_output("\nm_srcHeadingBlocks[]:\n");
	for(int i = 0; i < docWidget->m_srcHeadingBlocks.size(); ++i) {
		do_output(QString::number(docWidget->m_srcHeadingBlocks[i]) + "\n");
	}
	do_output("m_prvHeadingBlocks[]:\n");
	for(int i = 0; i < docWidget->m_prvHeadingBlocks.size(); ++i) {
		do_output(QString::number(docWidget->m_prvHeadingBlocks[i]) + "\n");
	}
}
const int N_LOOP = 1000;
const QString g_text = "body text body text body text body text body text body text body text body text \n";
void MainWindow::onAction_InsertFront() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QElapsedTimer timer;
    timer.start();
    QTextCursor cursor = docWidget->m_preview->textCursor();
    cursor.beginEditBlock();
    for(int i = 0; i < N_LOOP; ++i) {
        cursor.movePosition(QTextCursor::Start);
        cursor.insertText(g_text);
    }
    cursor.endEditBlock();
    docWidget->m_preview->setTextCursor(cursor);
    qint64 elapsedMs = timer.elapsed();
    //qDebug() << QString("[Benchmark] Insert Front * %1:").arg(N_LOOP) << elapsedMs << "ms (" 
    //         << timer.nsecsElapsed() / 1000.0 << "μs)";
    do_output(QString("[Benchmark] Insert Front * %1: %2ms\n").arg(N_LOOP).arg(elapsedMs));
}
void MainWindow::onAction_InsertBack() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QElapsedTimer timer;
    timer.start();
    QTextCursor cursor = docWidget->m_preview->textCursor();
    cursor.beginEditBlock();
    for(int i = 0; i < N_LOOP; ++i) {
	    cursor.movePosition(QTextCursor::End);
	    cursor.insertText(g_text);
    }
	cursor.endEditBlock();
	docWidget->m_preview->setTextCursor(cursor);
    qint64 elapsedMs = timer.elapsed();
    //qDebug() << QString("[Benchmark] Insert Front * %1:").arg(N_LOOP) << elapsedMs << "ms (" 
    //         << timer.nsecsElapsed() / 1000.0 << "μs)";
    do_output(QString("[Benchmark] Insert Front * %1: %2ms\n").arg(N_LOOP).arg(elapsedMs));
}
static QString g_script_1 = R"(
	TYPE "hoge"
	#CRLF
	#TYPE "xyzzzz"
	#CRLF
	#UP
)";
void MainWindow::onAction_RunPTS() {
	run_previewTestScript(g_script_1);
}
void MainWindow::run_previewTestScript(const QString &script) {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_preview->setFocus();
	QStringList lst = script.split('\n', Qt::SkipEmptyParts);
	for (const QString& line : lst) {
		QCoreApplication::processEvents();		//	溜まっているイベント処理
		QTextCursor cursor = docWidget->m_preview->textCursor();
        QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith("//") || trimmed.startsWith("#")) continue; // 空行やコメントをスキップ

        // コマンドと引数に分割 (最初のスペースで分ける)
        int ix = trimmed.indexOf(' ');
        QString cmd = trimmed.left(ix).toUpper();
        QString arg = (ix != -1) ? trimmed.mid(ix + 1) : "";

        // 引数のダブルクォーテーションを外す (もしあれば)
        if (arg.startsWith('"') && arg.endsWith('"')) {
            arg = arg.mid(1, arg.length() - 2);
        }
        if( cmd == "TYPE" ) {
        	if( !arg.isEmpty() ) cursor.insertText(arg);
        } else if( cmd == "CRLF" ) {
        	cursor.insertText("\n");
        } else if( cmd == "UP" ) {
        	cursor.movePosition(QTextCursor::Up);
        }
		docWidget->m_preview->setTextCursor(cursor);
	}
}
//----------------------------------------------------------------------
// viコマンド自動テスト用のテストケース構造体
struct ViTestCase {
    QString m_name;			// テスト名
    QString m_initialText;	// 初期テキスト（'┃' がカーソル位置）
    QStringList m_steps;	//	{viコマンド列, コマンド実行後テキスト（'|' がカーソル位置）}...
};

const QList<ViTestCase> viTestCases = {
#if 1
#if 0
    { "Basic i command",
        "┃\n",
        {
            "iabc", "ab┃c\n",
        }
    },
#endif
#if 0
    { "Insert with count ([num]i)", "┃\n",
        {
            "3ix", "xx┃x\n", // 1文字の複数回挿入（'xxx' を挿入後、Escで2番目の 'x' にスナップ）
            "u", "┃\n", // undoして元に戻す
            "3iabc", "abcabcab┃c\n", // 複数文字の複数回挿入（'abcabcabc' を挿入後、Escで最後の 'c' にスナップ）
            "u", "┃\n", // undoして元に戻す
            "1iabc", "ab┃c\n" // カウントが 1 の場合の挙動（通常の i と同一）
        }
    },
#endif
#if 0
    { "Basic ex command",
        "li┃ne1\nline2\nline3\n",
        {
            ":2", "line1\n┃line2\nline3\n", // 2行目行頭に移動
        }
    },
#endif
	//{ "Move cursor right",	"h┃ello\n", {"l", "he┃llo\n", "l", "hel┃lo\n", "l", "hell┃o\n", } },
	//{ "Move cursor left",	"h┃ello\n", {"h", "┃hello\n", "h", "┃hello\n", } },
	//{ "Visual mode",		"h┃ello\n", {"v", "h《┃e》llo\n", "l", "h《e┃l》lo\n", } },
#if 1		//	h j k l
	// 下移動 (j) の基本動作と最終行での境界制御
    { "Move cursor down (j)",
        "a┃bc\ndef\nghi\n",
        {
            "j", "abc\nd┃ef\nghi\n", // 2行目の同じ列に移動
            "j", "abc\ndef\ng┃hi\n", // 3行目の同じ列に移動
            "j", "abc\ndef\nghi\n┃"  // 改行によって作られた4行目（空行）に移動
        }
    },
    // 上移動 (k) の基本動作と先頭行での境界制御
    { "Move cursor up (k)",
        "abc\ndef\ng┃hi\n",
        {
            "k", "abc\nd┃ef\nghi\n", // 2行目の同じ列に移動
            "k", "a┃bc\ndef\nghi\n", // 1行目の同じ列に移動
            "k", "a┃bc\ndef\nghi\n"  // 先頭行のため上移動しない
        }
    },
    // 短い行を通過する際の「列位置の記憶（カラムメモリ）」の検証
    // ※ 1行目の4文字目（index 3）からスタートし、短い2行目を通過して、3行目で元の4文字目に復帰するかをテストします。
    { "Move vertically through short lines (Column Memory)",
        "lin┃e1\nab\nline3\n",
        {
            "j", "line1\na┃b\nline3\n",  // 2行目が短いため、一時的に2行目の末尾（index 1）に移動
            "j", "line1\nab\nlin┃e3\n",  // 3行目に降りると、元の列位置（index 3）に復帰する
            "k", "line1\na┃b\nline3\n",  // 再び2行目の末尾に制限される
            "k", "lin┃e1\nab\nline3\n"   // 1行目に戻ると、元の列位置（index 3）に完全復帰する
        }
    },
    // h と l が行境界（改行）を越えて回り込まないかの検証
    { "h and l boundaries (No wrapping)",
        "abc\n┃def\nghi\n",
        {
            "h", "abc\n┃def\nghi\n", // 行頭のため、h を押しても前の行の末尾に回り込まない
            "l", "abc\nd┃ef\nghi\n",
            "l", "abc\nde┃f\nghi\n", // 'f' はこの行の実質的な末尾（改行 \n の直前）
            "l", "abc\nde┃f\nghi\n"  // 行末のため、l を押しても次の行の先頭に回り込まない
        }
    },
    // カウント付き右移動 (nl) と行末でのクランプ処理
    { "Move right with count (nl)",
        "h┃ello world\n", // 'e' (index 1) からスタート
        {
            "3l", "hell┃o world\n", // 3文字右へ -> 'o' (index 4)
            "5l", "hello wor┃ld\n", // 5文字右へ -> 'l' (index 9)
            "5l", "hello worl┃d\n"  // 5文字右へ -> 行末の 'd' (index 10) でクランプされて止まる
        }
    },
    // カウント付き左移動 (nh) と行頭でのクランプ処理
    { "Move left with count (nh)",
        "hello wor┃ld\n", // 'l' (index 9) からスタート
        {
            "4h", "hello┃ world\n", // 4文字左へ -> 半角スペース (index 5)
            "10h", "┃hello world\n"  // 10文字左へ -> 行頭の 'h' (index 0) でクランプされて止まる
        }
    },
    // カウント付き下移動 (nj) と最終行でのクランプ処理
    { "Move down with count (nj)",
        "a┃bc\ndef\nghi\njkl\n", // 1行目の 'b' (line 0, index 1) からスタート
        {
            "2j", "abc\ndef\ng┃hi\njkl\n", // 2行下へ -> 3行目の 'h' (line 2, index 1)
            "5j", "abc\ndef\nghi\njkl\n┃"  // 5行下へ -> 末尾改行による5行目（空行）へ移動して止まる
        }
    },
    // カウント付き上移動 (nk) と先頭行でのクランプ処理
    { "Move up with count (nk)",
        "abc\ndef\nghi\nj┃kl\n", // 4行目の 'k' (line 3, index 1) からスタート
        {
            "2k", "abc\nd┃ef\nghi\njkl\n", // 2行上へ -> 2行目の 'e' (line 1, index 1)
            "5k", "a┃bc\ndef\nghi\njkl\n"  // 5行上へ -> 先頭行の 'b' (line 0, index 1) でクランプされて止まる
        }
    },
#endif
#if 1		//	w
    { "Move forward word (w) - Basic spacing",
        "┃abc def ghi",
        {
            "w", "abc ┃def ghi", // 次の単語 "def" の先頭へ移動
            "w", "abc def ┃ghi", // 次の単語 "ghi" の先頭へ移動
            "w", "abc def gh┃i"  // これ以上単語がないため、ファイル末尾の文字 'i' で停止
        }
    },
    { "Move forward word (w) - Across lines and empty lines",
        "┃abc\n  def\n\nghi",
        {
            "w", "abc\n  ┃def\n\nghi",
            "w", "abc\n  def\n┃\nghi", // ← 2回目は空行の先頭で止まる（Vimの正しい挙動）
            "w", "abc\n  def\n\n┃ghi", // ← 3回目で ghi の先頭へ移動
            "w", "abc\n  def\n\ngh┃i"  // ← 4回目で末尾クランプ
        }
    },
    { "Move forward word (w) - Across lines and empty lines(2)",
        "┃abc\n\n\ndef\n",
        {
            "w", "abc\n┃\n\ndef\n", // ← 1回目は空行の先頭で止まる（Vimの正しい挙動）
            "w", "abc\n\n┃\ndef\n", // ← 2回目も空行の先頭で止まる（Vimの正しい挙動）
            "w", "abc\n\n\n┃def\n", // ← 3回目で def の先頭へ移動
        }
    },
    { "Move forward word (w) - Punctuation boundaries",
        "┃abc.def!ghi",
        {
            "w", "abc┃.def!ghi", // 記号 "." の先頭で停止
            "w", "abc.┃def!ghi", // 次の英数字単語 "def" の先頭へ
            "w", "abc.def┃!ghi", // 記号 "!" の先頭で停止
            "w", "abc.def!┃ghi", // 次の英数字単語 "ghi" の先頭へ
            "w", "abc.def!gh┃i"  // ファイル末尾の文字 'i' で停止
        }
    },
    { "Move forward multiple words (num w) - Basic counts",
        "┃abc def ghi jkl mno",
        {
            "2w", "abc def ┃ghi jkl mno", // 2単語分移動して "ghi" の先頭へ
            "2w", "abc def ghi jkl ┃mno", // さらに2単語分移動して "mno" の先頭へ
            "3w", "abc def ghi jkl mn┃o"  // 3単語分移動（足りないためファイル末尾の文字 'o' で停止）
        }
    },
    { "Word motion and gg (2w, gg, 3w)",
        "┃abc def\nxyz hoge\n",
        {
            "2w", "abc def\n┃xyz hoge\n", // 'a' から 2w 移動して 'x' へ
            "gg", "┃abc def\nxyz hoge\n", // gg でファイルの先頭 ('a') へ戻る
            "3w", "abc def\nxyz ┃hoge\n"  // 'a' から 3w 移動して 'h' (hoge の頭) へ
        }
    },
    { "Move forward word (w) - Japanese word classes",
        "┃日本語ひらがなカタカナ。漢字",
        {
            "w", "日本語┃ひらがなカタカナ。漢字", // 漢字「日本語」を飛び越え、ひらがな「ひ」の先頭へ
            "w", "日本語ひらがな┃カタカナ。漢字", // ひらがな「ひらがな」を飛び越え、カタカナ「カ」の先頭へ
            "w", "日本語ひらがなカタカナ┃。漢字", // カタカナ「カタカナ」を飛び越え、記号「。」の先頭へ
            "w", "日本語ひらがなカタカナ。┃漢字", // 記号「。」を飛び越え、次の漢字「漢」の先頭へ
            "w", "日本語ひらがなカタカナ。漢┃字"  // 次の単語がないため、ファイル末尾の文字 '字' で停止
        }
    },
    { "Move forward word (w) - Japanese mixed with alphanumeric and spaces",
        "┃日本語 abc カタカナ 123。ひらがな",
        {
            "w", "日本語 ┃abc カタカナ 123。ひらがな", // スペースをスキップし、半角英字 "abc" の先頭へ
            "w", "日本語 abc ┃カタカナ 123。ひらがな", // スペースをスキップし、カタカナ "カタカナ" の先頭へ
            "w", "日本語 abc カタカナ ┃123。ひらがな", // スペースをスキップし、半角数字 "123" の先頭へ
            "w", "日本語 abc カタカナ 123┃。ひらがな", // スペース無しでの文字種変更を検知し、記号 "。" の先頭へ
            "w", "日本語 abc カタカナ 123。┃ひらがな", // スペース無しでの文字種変更を検知し、ひらがな "ひらがな" の先頭へ
            "w", "日本語 abc カタカナ 123。ひらが┃な"  // 次の単語がないため、末尾の文字 'な' で停止
        }
    },
    { "Move right/left (l/h) - Over emoji (surrogate pair)",
        "┃a😀b\n",
        {
            "l", "a┃😀b\n", // 絵文字（サロゲートペア）の先頭へ
            "l", "a😀┃b\n", // 絵文字を1文字として越える
            "h", "a┃😀b\n"  // 絵文字の先頭へ戻る
        }
    },
    { "Delete character (x) - Emoji (surrogate pair)",
        "a┃😀b\n",
        {
            "x", "a┃b\n" // 絵文字全体が1文字として削除される
        }
    },
    { "Move forward word (w) - Across emoji",
        "┃a😀b c\n",
        {
            "w", "a┃😀b c\n",
            "w", "a😀┃b c\n",
            "w", "a😀b ┃c\n"
        }
    },
#endif
#if 1		//	e
    { "Move to end of word (e) - Basic spacing",
        "┃abc def ghi",
        {
            "e", "ab┃c def ghi", // 現在の単語 "abc" の末尾 "c" へ移動
            "e", "abc de┃f ghi", // 次の単語 "def" の末尾 "f" へ移動
            "e", "abc def gh┃i"  // 次の単語 "ghi" の末尾 "i" へ移動
        }
    },
    { "Move to end of word (e) - Across lines and empty lines",
        "┃abc\n  def\n\nghi",
        {
            "e", "ab┃c\n  def\n\nghi", // 現在の単語 "abc" の末尾 "c" へ移動
            "e", "abc\n  de┃f\n\nghi", // 改行とインデントをスキップし、"def" の末尾 "f" へ
            "e", "abc\n  def\n\ngh┃i"  // 空行をスキップし、"ghi" の末尾 "i" へ
        }
    },
    { "Move to end of word (e) - Punctuation boundaries",
        "┃abc.def!ghi",
        {
            "e", "ab┃c.def!ghi", // 現在の単語 "abc" の末尾 "c" へ移動
            "e", "abc┃.def!ghi", // 記号 "." の末尾（記号自身）へ移動
            "e", "abc.de┃f!ghi", // 次の単語 "def" の末尾 "f" へ移動
            "e", "abc.def┃!ghi", // 記号 "!" の末尾（記号自身）へ移動
            "e", "abc.def!gh┃i"  // 次の単語 "ghi" の末尾 "i" へ移動
        }
    },
    { "Move to end of multiple words (num e) - Basic counts",
        "┃abc def ghi jkl mno",
        {
            "2e", "abc de┃f ghi jkl mno", // 2単語分移動して "def" の末尾 "f" へ
            "2e", "abc def ghi jk┃l mno", // さらに2単語分移動して "jkl" の末尾 "l" へ
            "3e", "abc def ghi jkl mn┃o"  // 3単語分移動（足りないためファイル末尾の文字 'o' で停止）
        }
    },
    { "Move to end of word (e) - Japanese word classes",
        "┃日本語ひらがなカタカナ。漢字",
        {
            "e", "日本┃語ひらがなカタカナ。漢字", // 漢字「日本語」の末尾「語」へ
            "e", "日本語ひらが┃なカタカナ。漢字", // ひらがな「ひらがな」の末尾「な」へ
            "e", "日本語ひらがなカタカ┃ナ。漢字", // カタカナ「カタカナ」の末尾「ナ」へ
            "e", "日本語ひらがなカタカナ┃。漢字", // 記号「。」の末尾（記号自身）へ
            "e", "日本語ひらがなカタカナ。漢┃字"  // 漢字「漢字」の末尾「字」へ
        }
    },
    { "Move to end of word (e) - Japanese mixed with alphanumeric and spaces",
        "┃日本語 abc カタカナ 123。ひらがな",
        {
            "e", "日本┃語 abc カタカナ 123。ひらがな", // 漢字「日本語」の末尾「語」へ
            "e", "日本語 ab┃c カタカナ 123。ひらがな", // 半角英字 "abc" の末尾 "c" へ
            "e", "日本語 abc カタカ┃ナ 123。ひらがな", // カタカナ "カタカナ" の末尾 "ナ" へ
            "e", "日本語 abc カタカナ 12┃3。ひらがな", // 半角数字 "123" の末尾 "3" へ
            "e", "日本語 abc カタカナ 123┃。ひらがな", // 記号 "。" の末尾（記号自身）へ
            "e", "日本語 abc カタカナ 123。ひらが┃な"  // ひらがな "ひらがな" の末尾 "な" へ
        }
    },
#endif
#if 1
    { "Move backward word (b) - Basic spacing",
        "abc def gh┃i",
        {
            "b", "abc def ┃ghi", // 現在の単語 "ghi" の先頭へ移動
            "b", "abc ┃def ghi", // 前の単語 "def" の先頭へ移動
            "b", "┃abc def ghi"  // 前の単語 "abc" の先頭へ移動
        }
    },
    { "Move backward word (b) - Across lines and empty lines",
        "abc\n  def\n\ngh┃i",
        {
            "b", "abc\n  def\n\n┃ghi", // 現在の単語 "ghi" の先頭へ移動
            "b", "abc\n  def\n┃\nghi", // 空行をスキップしない
            "b", "abc\n  ┃def\n\nghi", // 前の単語 "def" の先頭へ移動
            "b", "┃abc\n  def\n\nghi"  // インデントと改行をスキップし、前の単語 "abc" の先頭へ移動
        }
    },
    { "Move backward word (b) - Punctuation boundaries",
        "abc.def!gh┃i",
        {
            "b", "abc.def!┃ghi", // 現在の単語 "ghi" の先頭へ移動
            "b", "abc.def┃!ghi", // 記号 "!" の先頭（記号自身）へ移動
            "b", "abc.┃def!ghi", // 前の単語 "def" の先頭へ移動
            "b", "abc┃.def!ghi", // 記号 "." の先頭（記号自身）へ移動
            "b", "┃abc.def!ghi"  // 前の単語 "abc" の先頭へ移動
        }
    },
    { "Move backward multiple words (num b) - Basic counts",
        "abc def ghi jkl mn┃o",
        {
            "2b", "abc def ghi ┃jkl mno", // 2単語分戻って "jkl" の先頭へ（1b目で "mno" の先頭、2b目で "jkl" の先頭）
            "2b", "abc ┃def ghi jkl mno", // さらに2単語分戻って "def" の先頭へ
            "3b", "┃abc def ghi jkl mno"  // 3単語分戻る（足りないためファイル先頭の文字 'a' で停止）
        }
    },
    { "Move backward word (b) - Japanese word classes",
        "日本語ひらがなカタカナ。漢┃字",
        {
            "b", "日本語ひらがなカタカナ。┃漢字", // 漢字「漢字」の先頭「漢」へ
            "b", "日本語ひらがなカタカナ┃。漢字", // 記号「。」の先頭（記号自身）へ
            "b", "日本語ひらがな┃カタカナ。漢字", // カタカナ「カタカナ」の先頭「カ」へ
            "b", "日本語┃ひらがなカタカナ。漢字", // ひらがな「ひらがな」の先頭「ひ」へ
            "b", "┃日本語ひらがなカタカナ。漢字"  // 漢字「日本語」の先頭「日」へ
        }
    },
    { "Move backward word (b) - Japanese mixed with alphanumeric and spaces",
        "日本語 abc カタカナ 123。ひらが┃な",
        {
            "b", "日本語 abc カタカナ 123。┃ひらがな", // ひらがな「ひらがな」の先頭「ひ」へ
            "b", "日本語 abc カタカナ 123┃。ひらがな", // 記号 "。" の先頭（記号自身）へ
            "b", "日本語 abc カタカナ ┃123。ひらがな", // 半角数字 "123" の先頭 "1" へ
            "b", "日本語 abc ┃カタカナ 123。ひらがな", // カタカナ "カタカナ" の先頭 "カ" へ
            "b", "日本語 ┃abc カタカナ 123。ひらがな", // 半角英字 "abc" の先頭 "a" へ
            "b", "┃日本語 abc カタカナ 123。ひらがな"  // 漢字「日本語」の先頭「日」へ
        }
    },
#endif
#if 1
    // 基本的な空白区切り（wと同様の動作をするケース）
    { "Move forward WORD (W) - Basic spacing",
        "┃abc def ghi",
        {
            "W", "abc ┃def ghi", // 次のWORD "def" の先頭へ移動
            "W", "abc def ┃ghi", // 次のWORD "ghi" の先頭へ移動
            "W", "abc def gh┃i"  // これ以上WORDがないため、ファイル末尾の文字 'i' で停止
        }
    },
    // 記号ハンドリング（Wコマンドの真価：記号をスキップせずWORDの一部とする）
    { "Move forward WORD (W) - Punctuation handling",
        "┃foo-bar.baz qux",
        {
            // w コマンドなら「-」や「.」の場所で止まりますが、W は空白まで一気にジャンプします
            "W", "foo-bar.baz ┃qux", // 記号を含む "foo-bar.baz" を1つのWORDとして扱い、次の "qux" の先頭へ
            "W", "foo-bar.baz qu┃x"  // これ以上WORDがないため、末尾の文字 'x' で停止
        }
    },
    // 連続する空白と記号が混在するケース
    { "Move forward WORD (W) - Mixed punctuation and spacing",
        "┃a.b   c,d.e!  f",
        {
            "W", "a.b   ┃c,d.e!  f", // 複数の空白をスキップし、記号混じりの "c,d.e!" の先頭へ
            "W", "a.b   c,d.e!  ┃f", // "f" の先頭へ
            "W", "a.b   c,d.e!  ┃f"  // これ以上WORDがないため、末尾の文字 'f' で停止
        }
    },
    // 基本的な空白区切り（eと同様の動作をするケース）
    { "Move to end of WORD (E) - Basic spacing",
        "┃abc def ghi",
        {
            "E", "ab┃c def ghi", // 現在のWORD "abc" の末尾 'c' へ移動
            "E", "abc de┃f ghi", // 次のWORD "def" の末尾 'f' へ移動
            "E", "abc def gh┃i", // 次のWORD "ghi" の末尾 'i' へ移動
            "E", "abc def gh┃i"  // これ以上WORDがないため、末尾の文字 'i' で停止
        }
    },
    // 記号ハンドリング（Eコマンドの真価：記号をスキップして全体の末尾へ）
    { "Move to end of WORD (E) - Punctuation handling",
        "┃foo-bar.baz qux",
        {
            // e コマンドなら "foo" の末尾 'o' や "bar" の末尾 'r' で止まりますが、E は一気に 'z' まで進みます
            "E", "foo-bar.ba┃z qux", // 記号を含む "foo-bar.baz" 全体の末尾 'z' へ移動
            "E", "foo-bar.baz qu┃x"  // 次のWORD "qux" の末尾 'x' へ移動
        }
    },
    // WORDの途中から開始するケース
    { "Move to end of WORD (E) - Starting inside a WORD",
        "fo┃o-bar.baz   qux",
        {
            "E", "foo-bar.ba┃z   qux", // 現在のWORD "foo-bar.baz" の末尾 'z' へ移動
            "E", "foo-bar.baz   qu┃x"  // 空白をスキップし、次のWORD "qux" の末尾 'x' へ移動
        }
    },
    // 基本的な空白区切り（bと同様の動作をするケース）
    { "Move backward WORD (B) - Basic spacing",
        "abc def gh┃i",
        {
            "B", "abc def ┃ghi", // 現在のWORD "ghi" の先頭 'g' へ移動
            "B", "abc ┃def ghi", // 前のWORD "def" の先頭 'd' へ移動
            "B", "┃abc def ghi", // 前のWORD "abc" の先頭 'a' へ移動
            "B", "┃abc def ghi"  // これ以上戻れないため、先頭の文字 'a' で停止
        }
    },
    // 記号ハンドリング（Bコマンドの真価：記号をスキップして全体の先頭へ）
    { "Move backward WORD (B) - Punctuation handling",
        "foo-bar.baz qu┃x",
        {
            // b コマンドなら "baz" や "bar" の先頭や記号部分で細かく止まりますが、B は一気に 'f' まで戻ります
            "B", "foo-bar.baz ┃qux", // 現在のWORD "qux" の先頭 'q' へ移動
            "B", "┃foo-bar.baz qux"  // 空白をスキップし、前のWORD "foo-bar.baz" 全体の先頭 'f' へ移動
        }
    },
    // すでにWORDの先頭にいる状態から開始するケース
    { "Move backward WORD (B) - Starting at the start of a WORD",
        "foo-bar.baz   ┃qux",
        {
            "B", "┃foo-bar.baz   qux" // すでに "qux" の先頭にいるため、空白をスキップして前のWORD "foo-bar.baz" の先頭 'f' へ移動
        }
    },
#endif
	{ "Move to start of line (0)",
        "abc d┃ef\n  ghi\n\n",
        {
            "0", "┃abc def\n  ghi\n\n", // 1行目の絶対行頭（カラム0）に移動
            "j", "abc def\n┃  ghi\n\n", // 2行目の絶対行頭（カラム0）へ移動（縦移動のカラムメモリ検証）
            "l", "abc def\n ┃ ghi\n\n", // 右に1文字移動（1つ目のスペース）
            "l", "abc def\n  ┃ghi\n\n", // 右に1文字移動（2つ目のスペース）
            "0", "abc def\n┃  ghi\n\n", // インデントを無視して絶対行頭（カラム0）に戻る
            "j", "abc def\n  ghi\n┃\n",  // 3行目の空行に移動
            "0", "abc def\n  ghi\n┃\n"   // 空行で実行しても安全にその場にとどまる
        }
    },
	{ "Move to first non-blank character (^)",
        "abc d┃ef\n  ghi\n\n",
        {
            "^", "┃abc def\n  ghi\n\n", // 1行目の先頭文字（スペース無しの場合は絶対行頭）に移動
            "j", "abc def\n┃  ghi\n\n", // 2行目の絶対行頭に移動（カラム0）
            "^", "abc def\n  ┃ghi\n\n", // 2行目のインデントを考慮した最初の非空白文字 'g' に移動
            "j", "abc def\n  ghi\n┃\n",  // 3行目の空行に移動
            "^", "abc def\n  ghi\n┃\n"   // 空行で実行しても安全にとどまる
        }
    },
	{ "Move to end of line ($) and EOL memory",
        "a┃bc\n  defgh\n\nij\n",
        {
            "$", "ab┃c\n  defgh\n\nij\n", // 1行目の末尾 'c' に移動
            "j", "abc\n  defg┃h\n\nij\n", // 2行目の末尾 'h' に移動（スナップ先の長さが変わっても末尾を維持）
            "j", "abc\n  defgh\n┃\nij\n",  // 3行目の空行に移動
            "j", "abc\n  defgh\n\ni┃j\n",  // 4行目の末尾 'j' に移動（空行を跨いでも行末維持メモリが継続しているか）
            "0", "abc\n  defgh\n\n┃ij\n",  // 4行目の絶対行頭 'i' に移動（カラムメモリが 0 に上書きされる）
            "k", "abc\n  defgh\n┃\nij\n",  // 3行目の空行に戻る
            "k", "abc\n┃  defgh\n\nij\n"   // 2行目のカラム0（1つ目のスペース）に戻る（行末維持が解除されているか）
        }
    },
	{ "Move to end of line with count (<num>$) and EOL memory",
        "a┃bc\n  defgh\n\nij\n",
        {
            "2$", "abc\n  defg┃h\n\nij\n", // 2$: 1行下（2行目）の末尾 'h' に移動
            "k", "ab┃c\n  defgh\n\nij\n",  // k: 1行目の末尾 'c' に戻る（行末維持メモリが機能しているか）
            "4$", "abc\n  defgh\n\ni┃j\n",  // 4$: 3行下（4行目）の末尾 'j' に移動（空行を跨ぐ）
            "0", "abc\n  defgh\n\n┃ij\n",  // 0: 4行目の絶対行頭 'i' に移動（行末維持メモリが解除される）
            "k", "abc\n  defgh\n┃\nij\n",  // k: 3行目の空行に戻る
            "k", "abc\n┃  defgh\n\nij\n",  // k: 2行目のカラム0（1つ目のスペース）に戻る（行末維持が解除されていることの確認）
            "1$", "abc\n  defg┃h\n\nij\n", // 1$: 現在行（2行目）の末尾 'h' に移動（$ と同等）
            "10$", "abc\n  defgh\n\ni┃j\n", // 10$: 範囲外の大きなカウントは最終行（4行目）の末尾 'j' で止まる？
        }
    },
	{ "Move to end of last line with excessive count (<num>$)",
       "┃aaa\nbbb\n",
       {
           "3$", "aaa\nbb┃b\n", // 3$: カウント(3)が行数(2)を超過 → 最終行の末尾文字 'b' に移動（v0.3 #0803）
           "0", "aaa\n┃bbb\n",  // 0: 最終行の行頭に戻る
           "9$", "aaa\nbb┃b\n", // 9$: 大きなカウントでも最終行の末尾文字 'b' で止まる
       }
    },
	{ "Move to end of last line with excessive count (<num>$) - three lines",
	       "┃aaa\nbbb\nccc\n",
	       {
	           "2$", "aaa\nbb┃b\nccc\n", // 2$: 範囲内。2行目の末尾 'b' に移動
	           "0", "aaa\n┃bbb\nccc\n",  // 0: 2行目の行頭に戻る
	           "4$", "aaa\nbbb\ncc┃c\n", // 4$: カウント(4)が行数(3)を超過 → 最終行の末尾文字 'c' に移動
	       }
	},
	{ "Jump to matching bracket (%) - Basic and Search",
        "┃(abc [def] {ghi})\n",
        {
            "%", "(abc [def] {ghi}┃)\n", // 外側の '(' から対応する ')' にジャンプ
            "%", "┃(abc [def] {ghi})\n", // ')' から対応する '(' に戻る
            "l", "(┃abc [def] {ghi})\n", // カーソルを1文字右（'a'）に移動
            "%", "(abc [def┃] {ghi})\n", // 右側にある最初の括弧 '[' を自動検知し、そのペア ']' にジャンプ
            "%", "(abc ┃[def] {ghi})\n", // ']' からペアである '[' に戻る
            "l", "(abc [┃def] {ghi})\n", // カーソルを 'd' に移動
            "%", "(abc ┃[def] {ghi})\n", // 右側で最初に見つかる括弧 ']' を検知し、そのペアである '[' にジャンプ（Vim標準挙動）
            "%", "(abc [def┃] {ghi})\n"  // '[' から再びペアである ']' に戻る
        }
    },
	{ "Jump to matching bracket (%) - Nested",
        "┃(abc (def) ghi)\n",
        {
            "%", "(abc (def) ghi┃)\n", // 外側の '(' から、正しく「外側の ')'」にジャンプできるか
            "%", "┃(abc (def) ghi)\n", // 外側の ')' から、正しく「外側の '('」に戻れるか
        }
    },
    { "Jump to matching bracket (%) - Inner Nested",
        "(abc ┃(def) ghi)\n",
        {
            "%", "(abc (def┃) ghi)\n", // 内側の '(' から、正しく「内側の ')'」にジャンプできるか（外側を無視）
            "%", "(abc ┃(def) ghi)\n"  // 内側の ')' から、正しく「内側の '('」に戻れるか
        }
    },
    { "Find character (f and F) - Basic and Boundary",
        "┃abc def abc def\n",
        {
            "fa", "abc def ┃abc def\n", // 現在地 'a' の次の 'a'（カラム8）にジャンプ
            "fd", "abc def abc ┃def\n", // カムラ8より右側にある最初の 'd'（カラム12）にジャンプ
            "Fa", "abc def ┃abc def\n", // カラム12より左側にある最初の 'a'（カラム8）にジャンプ
            "Fb", "a┃bc def abc def\n", // カラム8より左側にある最初の 'b'（カラム1）にジャンプ
            "fx", "a┃bc def abc def\n", // 'x' は存在しないのでカーソルは移動しない
            "Fy", "a┃bc def abc def\n"  // 'y' は存在しないのでカーソルは移動しない
        }
    },
    { "Find character (f and F) - Line limitation",
        "┃abc\ndef\n",
        {
            "fd", "┃abc\ndef\n", // 'd' は次の行にあるため、f コマンドは移動しない（行を跨がない）
            "j",  "abc\n┃def\n", // 2行目の先頭 'd' に移動
            "ff", "abc\nde┃f\n", // 同一行内の 'f' にジャンプ
            "Fa", "abc\nde┃f\n"  // 'a' は前の行にあるため、F コマンドは移動しない（行を跨がない）
        }
    },
    { "Find character with count ([num]f and [num]F)",
        "┃abc abc abc abc\n",
        {
            "2fa", "abc abc ┃abc abc\n", // カラム0から、2番目の 'a'（カラム8）にジャンプ
            "2fa", "abc abc ┃abc abc\n", // カラム8から右側には 'a' が1つ（カラム12）しか無いため、2回に満たず「移動しない」
            "1fa", "abc abc abc ┃abc\n", // カラム8から、1番目の 'a'（カラム12）にジャンプ
            "3Fa", "┃abc abc abc abc\n", // カラム12から、左に向かって3番目の 'a'（カラム0）にジャンプ
            "4Fa", "┃abc abc abc abc\n"  // カラム0から左側には 'a' が存在しないため「移動しない」
        }
    },
    { "Find till character (t and T) - Basic and Count",
        "┃abc def abc def\n",
        {
            "td",  "abc┃ def abc def\n", // 次の 'd'（カラム4）の「手前」（カラム3：スペース）にジャンプ
            "tb",  "abc def ┃abc def\n", // 次の 'b'（カラム9）の「手前」（カラム8：'a'）にジャンプ
            "2td", "abc def ┃abc def\n", // カラム8から右側に 'd' は1つしかないため、2回に満たず「移動しない」
            "1td", "abc def abc┃ def\n", // カラム8から、1番目の 'd'（カラム12）の「手前」（カラム11：スペース）にジャンプ
            "Ta",  "abc def a┃bc def\n", // カラム11から、左の 'a'（カラム8）の「直後」（カラム9：'b'）にジャンプ
            "2Ta", "a┃bc def abc def\n", // カラム9から、左に2番目の 'a'（カラム0）の「直後」（カラム1：'b'）にジャンプ
            "tx",  "a┃bc def abc def\n", // 'x' は存在しないので移動しない
            "Ty",  "a┃bc def abc def\n"  // 'y' は存在しないので移動しない
        }
    },
    { "Find till character (t and T) - Line limitation",
        "┃abc\ndef\n",
        {
            "td", "┃abc\ndef\n", // 'd' は次の行にあるため、t コマンドは移動しない
            "j",  "abc\n┃def\n", // 2行目の先頭 'd' に移動
            "tf", "abc\nd┃ef\n", // 同一行内の 'f' の「手前」である 'e' にジャンプ
            "Ta", "abc\nd┃ef\n"  // 'a' は前の行にあるため、T コマンドは移動しない
        }
    },
    { "Repeat find character (; and ,)",
        "┃abc def abc def\n",
        {
            "fd", "abc ┃def abc def\n", // まず 'd' を前方検索（カラム4へ移動。これが「最後の検索」になる）
            ";",  "abc def abc ┃def\n", // 正方向（前方）に繰り返し検索（カラム12へ移動）
            ",",  "abc ┃def abc def\n", // 逆方向（後方）に繰り返し検索（カラム4へ移動）
            ";",  "abc def abc ┃def\n", // もう一度正方向に検索（カラム12へ移動）
            "2,", "abc def abc ┃def\n", // 逆方向に2回繰り返し（カラム12から左に 'd' は1つしかないため「移動しない」）
            "1,", "abc ┃def abc def\n", // 逆方向に1回繰り返し（カラム4へ移動）
            "Fa", "┃abc def abc def\n", // 今度は 'a' を後方検索（カラム0へ移動。これで「最後の検索」が上書きされる）
            "l",  "a┃bc def abc def\n", // 通常移動 'l' を実行（これで検索レジスタが壊れないことを確認）
            ";",  "┃abc def abc def\n", // 最後の検索 'Fa' を同じ方向（後方）に繰り返し（カラム0へ移動）
            ",",  "abc def ┃abc def\n", // 最後の検索 'Fa' を逆方向（前方）に繰り返し（カラム8へ移動）
            "2;", "abc def ┃abc def\n"  // 同じ方向（後方）に2回繰り返し（カラム8から左に 'a' は1つしかないため「移動しない」）
        }
    },
    { "Basic + command",
        "first┃ line\n"
        "second line\n",
        {
            "+", "first line\n"
                 "┃second line\n",       // 次の行の先頭に移動
        }
    },
    { "+ command with indentation (skips whitespace)",
        "first line\n"
        "  ┃second line\n"
        "    third line\n",
        {
            "+", "first line\n"
                 "  second line\n"
                 "    ┃third line\n",     // インデントの空白をスキップして 't' の上に移動
        }
    },
    { "+ command with count (2+)",
        "┃line1\n"
        "line2\n"
        "line3\n"
        "line4\n",
        {
            "2+", "line1\n"
                  "line2\n"
                  "┃line3\n"            // 2行下の行頭に移動
                  "line4\n",
        }
    },
    { "+ command at the last line",
        "first line\n"
        "sec┃ond line",
        {
            "+", "first line\n"
                 "sec┃ond line",       // 最終行では移動しない
        }
    },
    // =========================================================================
    //  - コマンド (前行の最初の非空白文字へ移動)
    // =========================================================================
    { "Basic - command",
        "first line\n"
        "sec┃ond line\n",
        {
            "-", "┃first line\n"        // 前の行の先頭に移動
                 "second line\n",
        }
    },
    { "- command with indentation (skips whitespace)",
        "    first line\n"
        "  second line\n"
        "thi┃rd line\n",
        {
            "-", "    first line\n"
                 "  ┃second line\n"      // インデントの空白をスキップして 's' の上に移動
                 "third line\n",
        }
    },
    { "- command with count (2-)",
        "line1\n"
        "line2\n"
        "line3\n"
        "li┃ne4\n",
        {
            "2-", "line1\n"
                  "┃line2\n"            // 2行上の行頭に移動
                  "line3\n"
                  "line4\n",
        }
    },
    { "- command at the first line",
        "fi┃rst line\n"
        "second line\n",
        {
            "-", "fi┃rst line\n"        // 1行目では移動しない
                 "second line\n",
        }
    },
    // -------------------------------------------------------------------------
    // G / gg (Line Jump) Commands
    // -------------------------------------------------------------------------
    { "Basic G command (jump to last line)",
        "┃first line\n"
        "second line\n"
        "third line\n",
        {
            "G", "first line\n"
                 "second line\n"
                 "┃third line\n",
        }
    },
    { "G command with indentation (skips leading whitespace)",
        "first ┃line\n"
        "second line\n"
        "    third indented line\n",
        {
            "G", "first line\n"
                 "second line\n"
                 "    ┃third indented line\n",
        }
    },
    { "G command on the last line (stays at last line)",
        "first line\n"
        "second ┃line\n",
        {
            "G", "first line\n"
                 "┃second line\n",
        }
    },
    { "Basic gg command (jump to first line)",
        "first line\n"
        "second line\n"
        "thi┃rd line\n",
        {
            "gg", "┃first line\n"
                  "second line\n"
                  "third line\n",
        }
    },
    { "gg command with indentation (skips leading whitespace)",
        "    first indented line\n"
        "second line\n"
        "thi┃rd line\n",
        {
            "gg", "    ┃first indented line\n"
                  "second line\n"
                  "third line\n",
        }
    },
    { "gg command on the first line (stays at first line)",
        "first ┃line\n"
        "second line\n",
        {
            "gg", "┃first line\n"
                  "second line\n",
        }
    },
    { "1G command (jump to first line)",
        "first line\n"
        "second line\n"
        "thi┃rd line\n",
        {
            "1G", "┃first line\n"
                  "second line\n"
                  "third line\n",
        }
    },
    { "G with line number ([num]G)",
        "first line\n"
        "second line\n"
        "third line\n"
        "fou┃rth line\n",
        {
            "2G", "first line\n"
                  "┃second line\n"
                  "third line\n"
                  "fourth line\n",
        }
    },
    { "[num]G exceeding line count (clamps to last line)",
        "┃first line\n"
        "second line\n"
        "third line\n",
        {
            "100G", "first line\n"
                    "second line\n"
                    "┃third line\n",
        }
    },
    { "[num]gg (jump to specific line with gg)",
        "┃first line\n"
        "second line\n"
        "third line\n"
        "fourth line\n",
        {
            "3gg", "first line\n"
                   "second line\n"
                   "┃third line\n"
                   "fourth line\n",
        }
    },
    { "[num]gg exceeding line count (clamps to last line)",
        "┃first line\n"
        "second line\n"
        "third line\n",
        {
            "50gg", "first line\n"
                    "second line\n"
                    "┃third line\n",
        }
    },
    // =========================================================================
    //  d+ / d- (オペレータ連携: 行単位削除)
    // =========================================================================
    { "d+ command (deletes current and next line)",
        "first\n"
        "sec┃ond\n"
        "third\n"
        "fourth\n",
        {
            "d+", "first\n"
                  "┃fourth\n",          // second と third の計2行を削除 (dj と同等)
        }
    },
    { "d- command (deletes current and previous line)",
        "first\n"
        "second\n"
        "thi┃rd\n"
        "fourth\n",
        {
            "d-", "first\n"
                  "┃fourth\n",          // third と second の計2行を削除 (dk と同等)
        }
    },
#if 1
    { "Delete character under cursor (x) - Basic",
        "a┃bc\n",
        {
            "x", "a┃c\n", // 'b' を削除、カーソルは右隣の文字 'c' へ移動
            "x", "┃a\n"   // 'c' を削除。行末の文字だったため、カーソルは左の 'a' に後退（\nには乗らない）
        }
    },
    { "Delete multiple characters (num x) - With count",
        "┃abcdef\n",
        {
            "3x", "┃def\n", // 3文字（a, b, c）を削除、カーソルは 'd' へ
            "5x", "┃\n"     // 残り3文字に対して5文字削除を指定。行を越えて削除せず、空行（┃\n）に
        }
    },
    { "Anchor test",
        "┃abcdef\n",
        {
            "vl", "《a┃b》cdef\n",	// a, b 選択、カーソルは b 位置
            "x", "┃cdef\n",     		// 被選択 a, b が削除される
            "u", "┃abcdef\n",
            "3lvh", "ab《┃cd》ef\n",	// d まで移動し cd 選択、カーソルは c 位置
            "x", "ab┃ef\n",     		// 被選択 cd が削除される
        }
    },
    { "Delete character before cursor (X) - Basic",
        "abc┃d\n",
        {
            "X", "ab┃d\n", // 'c' を削除、カーソルはそのまま 'd' を維持
            "X", "a┃d\n",  // 'b' を削除、カーソルはそのまま 'd' を維持
            "X", "┃d\n",   // 'a' を削除。これ以上左に文字がないため、カーソルは 'd'（行頭）へ
            "X", "┃d\n"    // 行頭での実行。削除されず、状態とカーソル位置を維持（0158の検証）
        }
    },
    { "Delete character before cursor (X) - Japanese",
        "あいう┃え\n",
        {
            "X", "あい┃え\n", // 'う' を削除、カーソルはそのまま 'え' を維持
            "X", "あ┃え\n",  // 'い' を削除、カーソルはそのまま 'え' を維持
            "X", "┃え\n",   // 'あ' を削除。行頭になったため、カーソルは 'え'（行頭）へ
            "X", "┃え\n"    // 行頭での実行。日本語でも何も起こらないことを確認
        }
    },
    { "Delete character before cursor (X) - Count",
        "abcde┃f\n",
        {
            "2X", "abc┃f\n", // 'd', 'e' の2文字を削除、カーソルはそのまま 'f' を維持
            "5X", "┃f\n"     // 5文字の削除を試みるが、存在する3文字のみ削除して行頭に留まる
        }
    },
    { "Delete character under cursor (x) - Japanese",
	    "あ┃いうえ\n",
	    {
	        "x", "あ┃うえ\n",  // 日本語1文字削除
	        "2x", "┃あ\n"      // count付き日本語削除
	    }
	},
	{ "Delete character under cursor (x) - Empty line",
	    "abc\n┃\ndef\n",
	    {
	        "x", "abc\n┃\ndef\n"  // 空行でxは何もしない（またはSPR #174相当）
	    }
	},
#endif
	// -------------------------------------------------------------------------
    // D (Delete to end of line) Commands
    // -------------------------------------------------------------------------
    { "Basic D command (delete from cursor to end of line)",
        "first ┃second third\n"
        "second line\n",
        {
            "D", "first┃ \n" // 末尾の空白文字の上にカーソルが乗る
                 "second line\n",
        }
    },
    { "D command in middle of word",
        "abc┃def ghi\n"
        "next line\n",
        {
            "D", "ab┃c\n"
                 "next line\n",
        }
    },
    { "D command at start of line (clears line content, keeps newline)",
        "┃first line\n"
        "second line\n",
        {
            "D", "┃\n"
                 "second line\n",
        }
    },
    { "D command at end of line (deletes last character)",
        "first lin┃e\n"
        "second line\n",
        {
            "D", "first li┃n\n"
                 "second line\n",
        }
    },
    { "D command on empty line (no-op)",
        "first line\n"
        "┃\n"
        "third line\n",
        {
            "D", "first line\n"
                 "┃\n"
                 "third line\n",
        }
    },
    { "D command with Japanese multibyte characters",
        "あいう┃えおかき\n"
        "二行目\n",
        {
            "D", "あい┃う\n"
                 "二行目\n",
        }
    },
    { "D command undo",
        "first ┃second third\n"
        "second line\n",
        {
            "D", "first┃ \n"
                 "second line\n",
            "u", "first ┃second third\n"
                 "second line\n",
        }
    },
    { "D command repeat with dot",
        "abc┃def\n"
        "123456\n",
        {
            "D", "ab┃c\n"
                 "123456\n",
            "j", "abc\n"
                 "12┃3456\n", // j移動後のカーソル位置（カラム2）
            ".", "abc\n"
                 "1┃2\n",
        }
    },
    { "D command with count (2D: deletes current cursor to next line end)",
        "first ┃second\n"
        "third fourth\n"
        "fifth line\n",
        {
            "2D", "first┃ \n"
                  "fifth line\n",
        }
    },
    //----------------------------------------------------------------------
    // 基本動作: 小文字は大文字に、大文字は小文字に変換され、カーソルが右へ進む
    { "Toggle case (~) - Basic",
        "┃hello\n",
        {
            "~", "H┃ello\n", // 'h' -> 'H', カーソルは右隣の 'e' へ
            "~", "HE┃llo\n", // 'e' -> 'E', カーソルは右隣の 'l' へ
            "~", "HEL┃lo\n"  // 'l' -> 'L', カーソルは右隣の 'l' へ
        }
    },
    // 大文字から小文字への変換
    { "Toggle case (~) - Uppercase to lowercase",
        "┃WORLD\n",
        {
            "~", "w┃ORLD\n", // 'W' -> 'w'
            "~", "wo┃RLD\n"  // 'O' -> 'o'
        }
    },
    // 行末での挙動: 変換されるが、改行(\n)には乗らないためカーソルはその文字に留まる
    { "Toggle case (~) - End of line",
        "a┃b\n",
        {
            "~", "a┃B\n",   // 'b' -> 'B' に変換されるが、行末のため 'B' の位置に留まる
            "~", "a┃b\n"    // 再び実行すると 'b' に戻り、カーソルは留まる
        }
    },
    // 記号・数字・空白: 大文字小文字がない文字は変化せず、カーソルのみ右へ進む
    { "Toggle case (~) - Non-alphabet characters",
        "┃1. a\n",
        {
            "~", "1┃. a\n", // 数字 '1' は不変、カーソルは '.' へ
            "~", "1.┃ a\n", // 記号 '.' は不変、カーソルは ' ' へ
            "~", "1. ┃a\n", // 空白 ' ' は不変、カーソルは 'a' へ
            "~", "1. ┃A\n"  // 'a' -> 'A'、行末のため 'A' に留まる
        }
    },
    // 日本語（マルチバイト文字）: 変化せずカーソルのみ右へ進む
    { "Toggle case (~) - Multibyte characters",
        "┃あa\n",
        {
            "~", "あ┃a\n", // 'あ' は不変、カーソルは 'a' へ
            "~", "あ┃A\n"  // 'a' -> 'A'、行末のため留まる
        }
    },
    // カウント付き実行 ([num]~)
    { "Toggle case (~) - With count",
        "┃hello world\n",
        {
            "3~", "HEL┃lo world\n", // 3文字反転してカーソルは4文字目 'l' へ
            "2~", "HELLO┃ world\n"  // 2文字反転してカーソルは空白 ' ' へ
        }
    },
    // カウントが行末を超える場合: 行末の文字まで反転して、行末文字でストップする
    { "Toggle case (~) - Count exceeds line end",
        "he┃llo\n",
        {
            "10~", "heLL┃O\n" // 行末まで全て反転し、最後の文字 'O' に留まる
        }
    },
    // 空行での挙動: 何も起きない（No-op）
    { "Toggle case (~) - Empty line",
        "┃\n",
        {
            "~", "┃\n"
        }
    },
    // ドットリピート (.)
    { "Toggle case (~) - Dot repeat",
        "┃abc\n",
        {
            "~", "A┃bc\n",
            ".", "AB┃c\n",
            ".", "AB┃C\n" // 行末に到達
        }
    },
    // Undo / Redo
    { "Toggle case (~) - Undo and Redo",
        "┃abc\n",
        {
            "~", "A┃bc\n",
            "u", "┃abc\n" // Undo で実行前の位置 (col 0) に戻る
        }
    },
    //----------------------------------------------------------------------
	{ "Basic i command", "┃\n",
        {
            "iabc", "ab┃c\n", // 空行での基本挿入（Escにより末尾の 'c' から1文字左にスナップ）
        }
    },
    { "Insert in middle of line", "ab┃c\n",
        {
            "ixyz", "abxy┃zc\n", // 文字の間での挿入（'c' の手前に 'xyz' を挿入し、Escで 'z' の上にスナップ）
        }
    },
    { "Insert with count ([num]i)", "┃\n",
        {
            "3ix", "xx┃x\n", // 1文字の複数回挿入（'xxx' を挿入後、Escで2番目の 'x' にスナップ）
            "u", "┃\n", // undoして元に戻す
            "3iabc", "abcabcab┃c\n", // 複数文字の複数回挿入（'abcabcabc' を挿入後、Escで最後の 'c' にスナップ）
            "u", "┃\n", // undoして元に戻す
            "1iabc", "ab┃c\n" // カウントが 1 の場合の挙動（通常の i と同一）
        }
    },
    { "Insert with count in middle of line", "de┃f\n",
        {
            "2ix", "dex┃xf\n", // 文字の間での複数回挿入（'f' の手前に 'xx' を挿入し、Escで2番目の 'x' にスナップ）
        }
    },
    { "Basic a command", "┃\n",
        {
            "aabc", "ab┃c\n", // 空行での追加（右側に文字がないためiと同様の挙動、Escで 'c' から1文字左にスナップ）
        }
    },
    { "Append in middle of line", "ab┃c\n",
        {
            "axyz", "abcxy┃z\n", // 文字の後ろへの追加（'c' の後ろに 'xyz' を追加し、Escで 'z' の上にスナップ）
        }
    },
    { "Append with count ([num]a)", "┃\n",
        {
            "3ax", "xx┃x\n", // 空行での複数回追加
            "u", "┃\n", // undoして元に戻す
            "2axyz", "xyzxy┃z\n" // 空行での複数文字の複数回追加（'xyzxyz' を追加後、Escで最後の 'z' にスナップ）
        }
    },
    { "Append with count in middle of line", "a┃b\n",
        {
            "2axyz", "abxyzxy┃z\n", // 文字の後ろへの複数回追加（'b' の後ろに 'xyzxyz' を追加し、Escで最後の 'z' にスナップ）
        }
    },
    { "Basic I command", "  abc┃ def\n",
        {
            "Ixyz", "  xy┃zabc def\n", // インデントを考慮し、最初の非空白文字 'a' の手前に 'xyz' を挿入（Escで 'z' にスナップ）
        }
    },
    { "I command without leading spaces", "abc┃ def\n",
        {
            "Ixyz", "xy┃zabc def\n", // 先頭にスペースがない場合は絶対行頭に挿入
        }
    },
    { "I command with count ([num]I)", "  ab┃c\n",
        {
            "3Ix", "  xx┃xabc\n", // インデント手前に 'xxx' を挿入後、Escで3番目の 'x' にスナップ
            "u", "  ┃abc\n", // undoして「編集開始位置である 'a'（カラム2）」にカーソルが戻る（Vim標準挙動！）
            "2Ixyz", "  xyzxy┃zabc\n" // インデント手前に 'xyzxyz' を挿入後、Escで最後の 'z' にスナップ
        }
    },
    { "Basic A command", "ab┃c\n",
        {
            "Axyz", "abcxy┃z\n", // 行末の後ろに 'xyz' を追加（Escで 'z' にスナップ）
        }
    },
    { "A command on empty line", "┃\n",
        {
            "Axyz", "xy┃z\n", // 空行での挙動（i や a と同様に絶対行頭に挿入される）
        }
    },
    { "A command with count ([num]A)", "ab┃c\n",
        {
            "3Ax", "abcxx┃x\n", // 行末の後ろに 'xxx' を追加後、Escで3番目の 'x' にスナップ
            "u", "ab┃c\n", // undoして元のテキスト（"abc"）に戻り、カーソルは行末の 'c' にスナップ（Vim標準挙動）
            "2Axyz", "abcxyzxy┃z\n" // 行末の後ろに 'xyzxyz' を追加後、Escで最後の 'z' にスナップ
        }
    },
    { "Basic s command",
        "a┃bc\n",
        {
            "sxyz", "axy┃zc\n", // 1文字置換して挿入（Escにより末尾の 'z' から1文字左にスナップ）
        }
    },
    { "s command with count",
        "a┃bc\n",
        {
            "2sxyz", "axy┃z\n",  // カウント指定：2文字（bc）を置換して挿入
        }
    },
    { "s command with large count",
        "a┃bc\n",
        {
            "5sxyz", "axy┃z\n",  // 範囲外のカウント：行末を超える場合は行末まで削除して置換
        }
    },
    { "s command at end of line",
        "ab┃c\n",
        {
            "sxyz", "abxy┃z\n", // 行末の1文字を置換して挿入（削除後に末尾へ挿入）
        }
    },
    { "s command on empty line",
        "┃\n",
        {
            "sxyz", "xy┃z\n",   // 空行での置換（削除するものがないため、実質的に i コマンドと同様の挙動）
        }
    },
    { "Basic C command",
        "a┃bc\n",
        {
            "Cxyz", "axy┃z\n", // カーソル位置（b）から行末までを置換して挿入
        }
    },
    { "C command at start of line",
        "┃abc\n",
        {
            "Cxyz", "xy┃z\n", // 行頭での挙動（行全体の置換）
        }
    },
    { "C command at end of line",
        "ab┃c\n",
        {
            "Cxyz", "abxy┃z\n", // 行末1文字での挙動
        }
    },
    { "C command on empty line",
        "┃\n",
        {
            "Cxyz", "xy┃z\n", // 空行での挙動（削除なしで挿入モードに移行）
        }
    },
    { "C command with count",
        "a┃bc\ndef\nghi\n",
        {
            "2Cxyz", "axy┃z\nghi\n", // 2行分（現在の行のカーソルから次の行の末尾まで）を削除して置換
        }
    },
    // -------------------------------------------------------------------------
    // o / O (Open line) Commands
    // -------------------------------------------------------------------------
    { "Basic o command (open line below)",
        "first ┃line\n"
        "second line\n",
        {
            "o", "first line\n"
                 "┃\n"
                 "second line\n",
        }
    },
    { "Basic O command (open line above)",
        "first line\n"
        "second ┃line\n",
        {
            "O", "first line\n"
                 "┃\n"
                 "second line\n",
        }
    },
    { "o command at the last line",
        "first line\n"
        "last ┃line\n",
        {
            "o", "first line\n"
                 "last line\n"
                 "┃\n",
        }
    },
    { "O command at the first line",
        "first ┃line\n"
        "second line\n",
        {
            "O", "┃\n"
                 "first line\n"
                 "second line\n",
        }
    },
    { "o command with whitespace autoindent",
        "    first indented ┃line\n"
        "second line\n",
        {
            "oX", "    first indented line\n"
                 "    ┃X\n" // 挿入文字最後の文字の上にカーソル
                 "second line\n",
        }
    },
    { "O command with whitespace autoindent",
        "first line\n"
        "    second indented ┃line\n",
        {
            "OX", "first line\n"
                 "    ┃X\n" // 4つ目の空白文字の上にカーソル
                 "    second indented line\n",
        }
    },
    { "o command with Markdown list item (- hoge)",
        "- first ┃item\n"
        "- second item\n",
        {
            "oXXX", "- first item\n"
                 "- XX┃X\n" // 末尾文字の上にカーソル
                 "- second item\n",
        }
    },
    { "O command with Markdown list item (- hoge)",
        "- first item\n"
        "- second ┃item\n",
        {
            "OXXX", "- first item\n"
                 "- XX┃X\n" // 末尾文字の上にカーソル
                 "- second item\n",
        }
    },
    { "o command with nested Markdown list item (  - child)",
        "  - nested ┃child\n"
        "next line\n",
        {
            "oXYZ", "  - nested child\n"
                 "  - XY┃Z\n" // 末尾の空白文字の上にカーソル
                 "next line\n",
        }
    },
    { "O command with nested Markdown list item (  - child)",
        "first line\n"
        "  - nested ┃child\n",
        {
            "OXYZ", "first line\n"
                 "  - XY┃Z\n" // 末尾の空白文字の上にカーソル
                 "  - nested child\n",
        }
    },
    { "o command undo",
        "- item ┃one\n"
        "- item two\n",
        {
            "oX", "- item one\n"
                 "- ┃X\n"
                 "- item two\n",
            "u", "- item on┃e\n" // Undo後は直前行の末尾文字（'e'）の上に着地する
                 "- item two\n",
        }
    },
    //----------------------------------------------------------------------
	// --- 1. 基本動作（行結合・空白挿入・インデント削除） ---
    { "Join lines (J) - Basic",
        "┃hello\nworld\n",
        {
            "J", "hello┃ world\n" // 2行をスペース1つ挟んで結合し、結合位置へカーソル移動
        }
    },
    { "Join lines (J) - Trim indentation",
        "┃foo\n    bar\n\tbaz\n",
        {
            "J", "foo┃ bar\n\tbaz\n", // 次行の先頭スペースを除去してスペース1つで結合
            "J", "foo bar┃ baz\n"     // 次行の先頭タブを除去してスペース1つで結合
        }
    },
    { "Join lines (J) - Trailing space on first line",
        "┃hello \nworld\n",
        {
            "J", "hello┃ world\n" // 前行末尾に空白がある場合、余分な空白は追加せず既存空白の位置にカーソル
        }
    },
    // --- 2. 空行との結合 ---
    { "Join lines (J) - Next line is empty",
        "┃first\n\nsecond\n",
        {
            "J", "first┃\nsecond\n" // 次の空行を削除して結合（余分な空白は付与しない）
        }
    },
    { "Join lines (J) - Current line is empty",
        "┃\n  second\n",
        {
            "J", "┃second\n" // 現在の空行と次行のインデントを詰めて結合
        }
    },
    // --- 3. 連続結合・カウント指定 ---
    { "Join lines (J) - Consecutive joins",
        "┃line1\nline2\nline3\n",
        {
            "J", "line1┃ line2\nline3\n", // 1行目と2行目を結合
            "J", "line1 line2┃ line3\n"  // 続けて3行目を結合
        }
    },
    { "Join lines (J) - With count (3J)",
        "┃line1\nline2\nline3\nline4\n",
        {
            "3J", "line1┃ line2 line3\nline4\n" // 3行まとめて結合（カーソルは最初の結合点）
        }
    },
    { "Join lines (J) - Count exceeds buffer lines",
        "┃line1\nline2\nline3\n",
        {
            "10J", "line1┃ line2 line3" // バッファ終端まで結合して停止（カーソルは最初の結合点）
        }
    },
    // --- 4. 境界値（最終行・1行バッファ：末尾改行なしでテスト） ---
    { "Join lines (J) - Last line (No-op)",
        "line1\n┃line2",
        {
            "J", "line1\n┃line2" // 最終行では何も起きず状態を維持
        }
    },
    { "Join lines (J) - Single line buffer (No-op)",
        "┃single line",
        {
            "J", "┃single line" // 1行のみのバッファでは何もしない
        }
    },
    // --- 5. ドットリピート & Undo ---
    { "Join lines (J) - Dot repeat",
        "┃1\n2\n3\n4\n",
        {
            "J", "1┃ 2\n3\n4\n", // 1行目と2行目を結合
            ".", "1 2┃ 3\n4\n"   // ドットリピートで3行目を結合
        }
    },
    { "Join lines (J) - Undo",
        "┃foo\nbar\n",
        {
            "J", "foo┃ bar\n", // 結合
            "u", "fo┃o\nbar\n"  // アンドゥで元の行の末尾文字位置に復元
        }
    },
    // Indent (>>) and Unindent (<<)
    // --- >> 基本動作 ---
    { "Indent line (>>) - Basic",
        "┃hello\n",
        {
            ">>", "  ┃hello\n" // 半角スペース2個挿入、カーソルは最初の非空白文字へ
        }
    },
    { "Indent line (>>) - Cursor in middle of line",
        "he┃llo\n",
        {
            ">>", "  ┃hello\n" // 行の途中にカーソルがあっても非空白文字の先頭へ移動
        }
    },
    { "Indent line (>>) - Preserve existing indent",
        "  ┃hello\n",
        {
            ">>", "    ┃hello\n" // 2スペースから4スペースへ追加インデント
        }
    },

    // --- >> カウント付き ---
    { "Indent line with count (2>>)",
        "┃aaa\nbbb\nccc\n",
        {
            "2>>", "  ┃aaa\n  bbb\nccc\n" // カレント行と次行の計2行をインデント
        }
    },
    { "Indent line with count (3>>)",
        "aaa\n┃bbb\nccc\nddd\n",
        {
            "3>>", "aaa\n  ┃bbb\n  ccc\n  ddd\n" // カレント行から3行インデント
        }
    },

    // --- >> Undo / Redo ---
    { "Indent line (>>) - Undo and Redo",
        "┃hello\n",
        {
            ">>", "  ┃hello\n",
            "u",  "┃hello\n",   // Undoで元の位置に戻る
            "U",  "  ┃hello\n"  // Redoで再びインデント
        }
    },
    { "Indent line with count (2>>) - Undo and Redo",
        "┃aaa\nbbb\n",
        {
            "2>>", "  ┃aaa\n  bbb\n",
            "u",   "┃aaa\nbbb\n",
            "U",   "  ┃aaa\n  bbb\n"
        }
    },

    // --- >> ドットリピート ---
    { "Indent line (>>) - Dot repeat",
        "┃hello\n",
        {
            ">>", "  ┃hello\n",
            ".",  "    ┃hello\n" // 同じ行でドットリピートしてさらにインデント
        }
    },

    // --- << 基本動作 ---
    { "Unindent line (<<) - Basic",
        "  ┃hello\n",
        {
            "<<", "┃hello\n" // 半角スペース2個削除
        }
    },
    { "Unindent line (<<) - Already at column 0 (No-op)",
        "┃hello\n",
        {
            "<<", "┃hello\n" // インデントがない場合は何も変化しない
        }
    },
    { "Unindent line (<<) - Odd spaces (1 space left)",
        " ┃hello\n",
        {
            "<<", "┃hello\n" // インデント幅（2）未満のスペース（1個）はすべて削除されて0個に
        }
    },
    { "Unindent line (<<) - Deep indent",
        "    ┃hello\n",
        {
            "<<", "  ┃hello\n" // 4スペースから2スペースへ
        }
    },

    // --- << カウント付き ---
    { "Unindent line with count (2<<)",
        "    ┃aaa\n  bbb\nccc\n",
        {
            "2<<", "  ┃aaa\nbbb\nccc\n" // 2行まとめてアンインデント
        }
    },

    // --- << Undo / Redo ---
    { "Unindent line (<<) - Undo and Redo",
        "  ┃hello\n",
        {
            "<<", "┃hello\n",
            "u",  "  ┃hello\n",
            "U",  "┃hello\n"
        }
    },
    { "Unindent line with count (2<<) - Undo and Redo",
        "  ┃aaa\n  bbb\n",
        {
            "2<<", "┃aaa\nbbb\n",
            "u",   "  ┃aaa\n  bbb\n",
            "U",   "┃aaa\nbbb\n"
        }
    },
    //----------------------------------------------------------------------
	// 1. 単純な dw
    { "Delete word (dw) - Basic",
        "┃abc def ghi\n",
        {
            "dw", "┃def ghi\n", // "abc " を削除、カーソルは "def" の先頭へ
            "dw", "┃ghi\n"     // "def " を削除、カーソルは "ghi" の先頭へ
        }
    },
    // 2. <num>dw, d<num>w, <num>d<num>w
    { "Delete word with counts (2dw, d2w, 2d2w)",
        "┃w1 w2 w3 w4 w5 w6 w7 w8 w9\n",
        {
            "2dw",  "┃w3 w4 w5 w6 w7 w8 w9\n", // 2単語 ("w1 w2 ") を削除
            "d2w",  "┃w5 w6 w7 w8 w9\n",       // 2単語 ("w3 w4 ") を削除
            "2d2w", "┃w9\n"                   // 2×2=4単語 ("w5 w6 w7 w8 ") を削除
        }
    },
    // 3. 行末単語の dw
    { "Delete word at end of line (dw)",
        "hello ┃world\n",
        {
            "dw", "hello┃ \n" // "world" を削除。改行(\n)は削除されないが、カーソルはひとつ左に移動
        }
    },
    // 4. 改行にカーソルがある場合の dw
    { "Delete word on newline (dw)",
        "first\n┃\nsecond\n",
        {
            "dw", "first\n┃second\n" // 改行文字(\n)自体が削除され、下の行と連結される
        }
    },
    // 5. 行をまたぐ <num>dw
    { "Delete words across lines (<num>dw)",
        "┃foo bar\nbaz qux\n",
        {
            "3dw", "┃qux\n" // 1:"foo ", 2:"bar\n", 3:"baz " の計3単語分を削除して改行を跨ぐ
        }
    },
    { "Basic dd command",
        "first\n"
        "sec┃ond\n"
        "third\n",
        {
            "dd", "first\n"
                  "┃third\n",         // カレント行を削除し、次行の行頭へ移動
        }
    },
    { "dd at the last line",
        "first\n"
        "second\n"
        "thi┃rd\n",
        {
            "dd", "first\n"
                  "┃second\n",        // 最終行削除時は直前行の行頭へ移動
        }
    },
    { "dd at the last line without trailing newline",
        "first\n"
        "second\n"
        "thi┃rd",
        {
            "dd", "first\n"
                  "┃second\n",          // 末尾改行がない最終行の削除
        }
    },
    { "dd on single line document",
        "hel┃lo\n",
        {
            "dd", "┃",                // 1行のみの文書で dd した場合は空文書
        }
    },
    { "dd with count (3dd)",
        "┃line1\n"
        "line2\n"
        "line3\n"
        "line4\n",
        {
            "3dd", "┃line4\n",        // 3行削除（※本体の SPR 0404 修正でパスするようになります）
        }
    },
    { "dd with count exceeding remaining lines",
        "line1\n"
        "li┃ne2\n"
        "line3\n",
        {
            "5dd", "┃line1\n",        // 残り行数以上は末尾まで削除し直前行へ
        }
    },
    { "dd repeat with dot",
        "┃line1\n"
        "line2\n"
        "line3\n",
        {
            "dd", "┃line2\n"
                  "line3\n",
            ".",  "┃line3\n",         // '.' でカレント行の削除を繰り返し
        }
    },
    { "dd undo",
        "first\n"
        "sec┃ond\n"
        "third\n",
        {
            "dd", "first\n"
                  "┃third\n",
            "u",  "first\n"
                  "┃second\n"
                  "third\n",          // Undo で元の行・先頭位置が復元される
        }
    },
    { "dd with count undo",
        "┃line1\n"
        "line2\n"
        "line3\n"
        "line4\n",
        {
            "3dd", "┃line4\n",
            "u",   "┃line1\n"
                   "line2\n"
                   "line3\n"
                   "line4\n",
        }
    },
    { "dd and put (paste linewise)",
        "fi┃rst\n"
        "second\n"
        "third\n",
        {
            "dd", "┃second\n"
                  "third\n",
            "p",  "second\n"
                  "┃first\n"
                  "third\n",          // 削除行を下に行単位でペースト
        }
    },
    //
    { "dw and put (characterwise p)",
        "a ┃word in line\n",
        {
            "dw", "a ┃in line\n",
            "p",  "a iword┃ n line\n",
        }
    },
    { "dw and Put (characterwise P)",
        "a ┃word in line\n",
        {
            "dw", "a ┃in line\n",
            "P",  "a word┃ in line\n",
        }
    },
    { "de and put (characterwise p)",
        "┃abc def\n",
        {
            "de", "┃ def\n",
            "l",  " ┃def\n",
            "p",  " dab┃cef\n",          // 'd' の後ろに "abc" が入り、'c' の上にカーソル
        }
    },
    // =========================================================================
    //  dh (左方向・文字単位削除)
    // =========================================================================
    { "Basic dh command",
        "a┃bc\n",
        {
            "dh", "┃bc\n",              // カーソル手前の 'a' を削除（カーソルは 'b' の上）
        }
    },
    { "dh at the beginning of line",
        "┃abc\n",
        {
            "dh", "┃abc\n",             // 行頭では何も削除されない
        }
    },
    { "dh with count (3dh)",
        "abcd┃efg\n",
        {
            "3dh", "a┃efg\n",           // 手前の 'b', 'c', 'd' の3文字を削除
        }
    },
    { "dh with double count (2d2h = 4 characters)",
        "abcdef┃g\n",
        {
            "2d2h", "ab┃g\n",           // 手前の 2x2=4 文字 ('c', 'd', 'e', 'f') を削除
        }
    },
    //  dl (右方向・文字単位削除 / x と同等)
    // =========================================================================
    { "Basic dl command",
        "a┃bc\n",
        {
            "dl", "a┃c\n",              // カレント文字 'b' を削除
        }
    },
    { "dl with count (3dl)",
        "a┃bcdefg\n",
        {
            "3dl", "a┃efg\n",           // 'b', 'c', 'd' の3文字を削除
        }
    },
    { "dl with double count (3d2l = 6 characters)",
        "a┃bcdefghijk\n",
        {
            "3d2l", "a┃hijk\n",         // 3x2=6 文字 ('b'〜'g') を削除
        }
    },
    { "dl at the end of line",
        "ab┃c\n",
        {
            "dl", "a┃b\n",              // 行末文字 'c' を削除（カーソルは1つ左の 'b' にスナップ）
        }
    },
    // =========================================================================
    //  dj (下方向・行単位削除: カレント行 + 下の行)
    // =========================================================================
    { "Basic dj command (deletes 2 lines: current and below)",
        "first\n"
        "sec┃ond\n"
        "third\n"
        "fourth\n",
        {
            "dj", "first\n"
                  "┃fourth\n",          // second と third の計2行を削除
        }
    },
    { "dj with count (d2j = deletes 3 lines)",
        "first\n"
        "sec┃ond\n"
        "third\n"
        "fourth\n"
        "fifth\n",
        {
            "d2j", "first\n"
                   "┃fifth\n",          // second, third, fourth の計3行（カレント+2行）を削除
        }
    },
    { "dj with double count (2d2j = 4 lines down, deletes 5 lines)",
        "line1\n"
        "li┃ne2\n"
        "line3\n"
        "line4\n"
        "line5\n"
        "line6\n"
        "line7\n",
        {
            "2d2j", "line1\n"
                    "┃line7\n",         // line2〜line6 の計5行（カレント+4行）を削除
        }
    },
    { "dj at the last line",
        "first\n"
        "sec┃ond",
        {
            "dj", "first\n"
                  "sec┃ond",          // 下に行がないため何も削除されない
        }
    },
    // =========================================================================
    //  dk (上方向・行単位削除: カレント行 + 上の行)
    // =========================================================================
    { "Basic dk command (deletes 2 lines: current and above)",
        "first\n"
        "second\n"
        "thi┃rd\n"
        "fourth\n",
        {
            "dk", "first\n"
                  "┃fourth\n",          // third と second の計2行を削除（カーソルは繰り上がった fourth の行頭）
        }
    },
    { "dk with count (d2k = deletes 3 lines)",
        "first\n"
        "second\n"
        "third\n"
        "fou┃rth\n"
        "fifth\n",
        {
            "d2k", "first\n"
                   "┃fifth\n",          // fourth, third, second の計3行（カレント+上2行）を削除
        }
    },
    { "dk at the first line",
        "fi┃rst\n"
        "second\n",
        {
            "dk", "fi┃rst\n"
                  "second\n",           // 上に行がないため何も削除されない
        }
    },
    // =========================================================================
    //  d{h,j,k,l} の Undo テスト
    // =========================================================================
    { "dj undo",
        "first\n"
        "sec┃ond\n"
        "third\n"
        "fourth\n",
        {
            "dj", "first\n"
                  "┃fourth\n",
            "u",  "first\n"
                  "┃second\n"          // Undo で2行とも一度に復元
                  "third\n"
                  "fourth\n",
        }
    },
    { "3d2l undo",
        "a┃bcdefghijk\n",
        {
            "3d2l", "a┃hijk\n",
            "u",    "a┃bcdefghijk\n",   // Undo で6文字まとめて復元
        }
    },
    // --- 行単位削除（dd）後の P（上に行挿入） ---
    { "dd and Put (paste linewise above)",
        "first\n"
        "sec┃ond\n"
        "third\n",
        {
            "dd", "first\n"
                  "┃third\n",
            "P",  "first\n"
                  "┃second\n"          // 挿入された second 行の行頭
                  "third\n",
        }
    },
    { "2dd and Put (paste linewise above)",
        "first\n"
        "sec┃ond\n"
        "third\n"
        "fourth\n",
        {
            "2dd", "first\n"
                   "┃fourth\n",          // "second\nthird\n" の2行を削除（カーソルは fourth の行頭）
            "P",   "first\n"
                   "┃second\n"          // fourth の上に2行ペースト（カーソルは挿入先頭行の行頭）
                   "third\n"
                   "fourth\n",
        }
    },
    { "2dd and put (paste linewise below)",
        "first\n"
        "sec┃ond\n"
        "third\n"
        "fourth\n",
        {
            "2dd", "first\n"
                   "┃fourth\n",          // "second\nthird\n" の2行を削除
            "p",   "first\n"
                   "fourth\n"
                   "┃second\n"          // fourth の下に2行ペースト（カーソルは挿入先頭行の行頭）
                   "third\n",
        }
    },
    //	x and .
    { "Delete and .(x <move> .)",
        "a┃bc def\n",
        {
            "x",	"a┃c def\n",		// "b" を削除
            "w",	"ac ┃def\n",		// 移動が成功しているか？
            ".",	"ac ┃ef\n", 		// "d" も削除
        }
    },
    //	dw and .
    { "Delete word and .(dw <move> .)",
        "┃abc def ghi j\n",
        {
            "dw", "┃def ghi j\n",		// "abc" を削除
            "w",     "def ┃ghi j\n",	// 移動が成功しているか？
            ".",	 "def ┃j\n", 		// "ghi" も削除
        }
    },
    //	cw
    { "Change word (cw) - Basic",
        "┃abc def ghi\n",
        {
            "cwxyz", "xy┃z def ghi\n",  // "abc" を "xyz" に置換
            "w",     "xyz ┃def ghi\n",  // 移動が成功しているか？
            ".",	 "xyz xy┃z ghi\n",  // "def" も "xyz" に置換
        }
    },
    { "Change word (cw) - Undo",
        "┃abc def\n",
        {
            "cwxyz", "xy┃z def\n",  // "abc" を "xyz" に置換
            "u",     "┃abc def\n",
        }
    },
    // cw 詳細ケース：#if 0 で無効化されていたものを 2026-11-03 に有効化（期待値は実 Vim 9.1 で検証済み）
    { "Change word (cw) - Basic (delete only)",
        "┃abc def ghi\n",
        {
            "cw", "┃ def ghi\n"  // "abc" のみを削除（空白は残る）
        }
    },

    // 2. 単語の途中からの cw
    { "Change word (cw) - From middle of word",
        "he┃llo world\n",
        {
            "cw", "h┃e world\n"  // "llo" のみを削除（空白は残る）
        }
    },

    // 3. 1文字だけの単語での cw
    { "Change word (cw) - Single character word",
        "┃a b c\n",
        {
            "cw", "┃ b c\n"      // "a" のみを削除（空白は残る）
        }
    },

    // 4. 空白（スペース）上からの cw
    // （単語ではなく空白上で cw を実行した場合は、次の単語の手前までの空白が削除される）
    { "Change word (cw) - On whitespace",
        "abc  ┃  def\n",
        {
            "cw", "abc ┃ def\n"  // カーソル位置以降の空白を削除
        }
    },

    // 5. 記号と単語の混在（記号の連続も単語扱い）
    { "Change word (cw) - Punctuation and symbols",
        "┃foo->bar = 1;\n",
        {
            "cw", "┃->bar = 1;\n" // "foo" のみを削除
        }
    },
    { "Change word (cw) - On symbols",
        "foo┃->bar = 1;\n",
        {
            "cw", "fo┃obar = 1;\n" // "->" のみを削除
        }
    },

    // 6. 単語の直後に記号が続く場合
    { "Change word (cw) - Word followed by punctuation",
        "┃hello, world\n",
        {
            "cw", "┃, world\n"   // "hello" のみを削除
        }
    },

    // 7. 行末の単語での cw
    { "Change word (cw) - End of line word",
        "foo ┃bar\nnext\n",
        {
            "cw", "foo┃ \nnext\n" // "bar" を削除（改行は残る）
        }
    },
    // 1. cw で単語を置換し、次の単語へ移動してドットリピート (.)
    { "Change word (cw) and repeat with dot (.)",
        "┃foo bar baz\n",
        {
            "cwnew", "ne┃w bar baz\n", // "foo" を "new" に変更（Escでカーソルは末尾の'w'へ）
            "w",          "new ┃bar baz\n", // 次の単語 "bar" の先頭へ移動
            ".",          "new ne┃w baz\n"  // "bar" が "new" に置換される
        }
    },

    // 2. 文字数の異なる単語に対するドットリピート（短い単語 → 長い単語）
    { "Change word (cw) - Repeat on different length word",
        "┃a very_long_word end\n",
        {
            "cwtarget", "targe┃t very_long_word end\n", // 1文字の "a" を "target" に置換
            "w",             "target ┃very_long_word end\n",  // 長い単語の先頭へ移動
            ".",             "target targe┃t end\n"           // 長い単語全体が "target" に置換される
        }
    },

    // 3. 単語の途中からの cw をドットリピート
    // (ドットリピート時もカーソル位置から単語末尾までを置換)
    { "Change word (cw) - Repeat from middle of word",
        "he┃llo world\n",
        {
            "cwy", "he┃y world\n", // "llo" を "y" に置換
            "w",        "hey ┃world\n",
            "l",        "hey w┃orld\n", // "world" の途中に移動
            ".",        "hey w┃y\n"     // "orld" が "y" に置換される
        }
    },

    // 4. 文字を入力せずにEscした場合（単語の削除操作としてリピート）
    { "Change word (cw) - Empty change repeated",
        "┃abc def ghi\n",
        {
            "cw", "┃ def ghi\n", // 何も入力せずにEsc（単語のみ削除）
            "w",       " ┃def ghi\n", // 次の単語へ移動
            ".",       "┃  ghi\n"     // "def" が削除される
        }
    },

    //----------------------------------------------------------------------
    // --- 1. 基本動作 (cc / S での行置換) ---
    { "Change line (cc) - Basic",
        "┃old line\n",
        {
            "ccnew line", "new lin┃e\n"
        }
    },
    { "Substitute line (S) - Basic",
        "┃old line\n",
        {
            "Snew line", "new lin┃e\n"
        }
    },

    // --- 2. カーソルが行の途中にある場合（行全体の変更） ---
    { "Change line (cc) - Cursor in middle of line",
        "foo ┃bar baz\n",
        {
            "cctest", "tes┃t\n"
        }
    },

    // --- 3. インデントの保持（Autoindent 挙動） ---
    { "Change line (cc) - Preserve leading whitespace",
        "    ┃indented text\n",
        {
            "cchello", "    hell┃o\n"
        }
    },
    { "Substitute line (S) - Preserve tab indentation",
        "\t┃tab indented\n",
        {
            "Shello", "\thell┃o\n"
        }
    },

    // --- 4. 空行での実行 ---
    { "Change line (cc) - On empty line",
        "line1\n┃\nline3\n",
        {
            "ccinserted", "line1\ninserte┃d\nline3\n"
        }
    },

    // --- 5. カウント指定 (2cc / 3S: 複数行を1行に置換) ---
    // ※ viMarkdown 側の「[count]行削除」ロジック修正後にパスします
    { "Change line (cc) - With count (2cc)",
        "┃line1\nline2\nline3\n",
        {
            "2ccreplaced", "replace┃d\nline3\n"
        }
    },
    { "Substitute line (S) - With count (3S)",
        "┃line1\nline2\nline3\nline4\n",
        {
            "3Snew", "ne┃w\nline4\n"
        }
    },

    // --- 6. ドットリピート (.) 連携 ---
    { "Change line (cc) - Dot repeat",
        "┃first\nsecond\nthird\n",
        {
            "ccchanged", "change┃d\nsecond\nthird\n"
        }
    },

    // --- 7. Undo / Redo 連携 ---
    { "Change line (cc) - Undo and Redo",
        "┃original text\n",
        {
            "ccupdated", "update┃d\n",
            "u",             "┃original text\n",
            "U",             "update┃d\n"
        }
    },
    //----------------------------------------------------------------------
    // 基本動作: 1行ヤンクして下に貼り付け (yy -> p)
    // ※ yy 実行直後はカーソル位置もテキストも変化しない
    { "Yank line (yy) - Basic and put below (p)",
        "┃first\nsecond\n",
        {
            "yy", "┃first\nsecond\n", // テキストもカーソルも不変
            "p",  "first\n┃first\nsecond\n" // 下の行に貼り付けられ、カーソルは新しい行へ
        }
    },
    // 1行ヤンクして上に貼り付け (yy -> P)
    { "Yank line (yy) - Put above (P)",
        "first\n┃second\n",
        {
            "yy", "first\n┃second\n",
            "P",  "first\n┃second\nsecond\n" // ※実装に応じて "first\n ┃second\nsecond\n"
        }
    },
    // 行の途中にカーソルがあっても行全体をヤンクし、カーソル位置が動かないこと
    { "Yank line (yy) - Cursor in middle of line",
        "he┃llo\nworld\n",
        {
            "yy", "he┃llo\nworld\n", // 行の途中でも行全体がヤンクされ、カーソルは 'l' のまま
            "p",  "hello\n┃hello\nworld\n"
        }
    },
    // 最終行でのヤンクと貼り付け
    { "Yank line (yy) - At last line",
        "first\n┃last\n",
        {
            "yy", "first\n┃last\n",
            "p",  "first\nlast\n┃last\n"
        }
    },
    // カウント付きヤンク (2yy)
    { "Yank line (yy) - With count (2yy)",
        "┃line1\nline2\nline3\n",
        {
            "2yy", "┃line1\nline2\nline3\n", // 2行分ヤンク
            "p",   "line1\n┃line1\nline2\nline2\nline3\n" // 下に2行貼り付け
        }
    },
    // 空行のヤンクと貼り付け
    { "Yank line (yy) - Empty line",
        "first\n┃\nthird\n",
        {
            "yy", "first\n┃\nthird\n",
            "p",  "first\n\n┃\nthird\n"
        }
    },
    // インデントを持つ行のヤンクと貼り付け
    // ※ linewise put は通常、貼り付けた行のインデント先頭（非空白文字）にカーソルが乗る
    { "Yank line (yy) - Preserve indentation",
        "┃  indented\nnext\n",
        {
            "yy", "┃  indented\nnext\n",
            "p",  "  indented\n  ┃indented\nnext\n"
        }
    },
    // ドットリピート (.) の対象外（ヤンクはテキストを変更しないため、直前の変更を繰り返す）
    // 例: dd で削除した後、yy して . を押しても、yy ではなく dd が繰り返される
    { "Yank line (yy) - Does not overwrite dot repeat",
        "┃line1\nline2\nline3\nline4\n",
        {
            "dd", "┃line2\nline3\nline4\n", // 1行削除（直前の変更は dd）
            "yy", "┃line2\nline3\nline4\n", // ヤンク（変更ではない）
            ".",  "┃line3\nline4\n"        // . は yy ではなく直前の dd が実行される
        }
    },

    // Y コマンド（標準 vi / Vim では yy と同一の行ヤンク）
    { "Yank line (Y) - Basic",
        "┃alpha\nbeta\n",
        {
            "Y", "┃alpha\nbeta\n", // yy と同じくテキスト・カーソル不変
            "p", "alpha\n┃alpha\nbeta\n"
        }
    },
    // Y コマンドのカウント付き (2Y)
    { "Yank line (Y) - With count (2Y)",
        "┃one\ntwo\nthree\n",
        {
            "2Y", "┃one\ntwo\nthree\n",
            "p",  "one\n┃one\ntwo\ntwo\nthree\n"
        }
    },
    // Y コマンド（末尾改行のない EOF 行での行ヤンク）
    { "Yank line (Y) - At EOF line without trailing newline",
        "alpha\n┃beta", // beta の末尾に \n がない状態
        {
            "Y", "alpha\n┃beta", // ヤンク後もテキスト・カーソル位置は不変
            "p", "alpha\nbeta\n┃beta\n" // 下に新しい行としてペーストされ、末尾に改行が付与される
        }
    },
    // Y コマンド（空の EOF 行での行ヤンク）
    { "Yank line (Y) - Empty EOF line",
        "alpha\n┃",
        {
            "Y", "alpha\n┃",       // テキスト・カーソル位置は不変（バッファには "\n" が入る）
            "p", "alpha\n\n┃\n"      // 下に空行が挿入され、カーソルは新しく作られた空行へ
        }
    },
    // Y コマンド（完全に空のファイルでの行ヤンク）
    { "Yank line (Y) - Completely empty document",
        "┃",
        {
            "Y", "┃",              // バッファには "\n" が入る
            "p", "\n┃\n"             // 下に空行が挿入される（結果として2行の空行になる）
        }
    },
    // 途中行をヤンクし、末尾改行のない EOF 行で linewise p するテスト
    { "Linewise put (p) - At EOF line without trailing newline",
        "┃abc\nxyz",   // 1行目にカーソルがあり、最終行(xyz)には末尾改行がない
        {
            "Y", "┃abc\nxyz",      // 1行目を linewise ヤンク
            "j", "abc\n┃xyz",      // EOF 行へ移動
            "p", "abc\nxyz\n┃abc\n"  // xyz の下に新しい行として貼り付けられ、カーソルは新行へ
        }
    },
    { "Yank word (yw) - Paste after cursor",
        "┃foo bar\n",
        {
            "yw", "┃foo bar\n", // テキスト・カーソル不変（"foo " がヤンクされる）
            "w",  "foo ┃bar\n",
            "p",  "foo bfoo┃ ar\n" // カーソルはペーストした最終文字（空白）へ
        }
    },
    { "Yank to end of word (ye) - Paste after cursor",
        "┃foo bar\n",
        {
            "ye", "┃foo bar\n", // テキスト・カーソル不変（"foo" がヤンクされる）
            "w",  "foo ┃bar\n",
            "p",  "foo bfo┃oar\n" // カーソルはペーストした最終文字へ
        }
    },
    { "Yank to end of line (y$) - Paste after cursor",
        "foo ┃bar\n",
        {
            "y$", "foo ┃bar\n", // テキスト・カーソル不変（"bar" がヤンクされる）
            "0",  "┃foo bar\n",
            "p",  "fba┃roo bar\n" // カーソルはペーストした最終文字へ
        }
    },
	//	s で改行を挿入し、. で繰り返す (#1279)
	{ "Substitute newline and dot repeat (s <CR> .)",
	    "┃abc\ndef\n",
	    {
	        "s\n", "\n┃bc\ndef\n",   // "a" を改行に置換（Esc後カーソルは "bc" の行頭）
	        ".",   "\n\n┃c\ndef\n",   // 移動せず . → "b" も改行に置換されるはず
	        "j",   "\n\nc\n┃def\n",   // "def" の行頭へ移動
	        ".",   "\n\nc\n\n┃ef\n",  // . → "d" も改行に置換されるはず
	    }
	},
	{ "Substitute text+newline and dot repeat (s X<CR> .)",
	    "┃abc\ndef\n",
	    {
	        "sX\n", "X\n┃bc\ndef\n",  // "a" を "X\n" に置換（Esc後カーソルは "bc" の行頭）
	        "j",    "X\nbc\n┃def\n",  // "def" の行頭へ移動
	        ".",    "X\nbc\nX\n┃ef\n",  // . → "d" が "X\n" に置換されるはず
	    }
	},
    //----------------------------------------------------------------------
    // --- カウント指定の文字単位ペースト (<num>p / <num>P) ---
    { "characterwise put with count (3p)",
        "a┃bc\n",
        {
            "x",  "a┃c\n",              // 'b' を削除
            "3p", "acbb┃b\n",           // 'c' の後ろに 'b' を3回ペースト（期待値を修正）
        }
    },
    { "characterwise Put with count (3P)",
        "a┃bc\n",
        {
            "x",  "a┃c\n",              // 'b' を削除
            "3P", "abb┃bc\n",           // 'c' の手前に 'b' を3回ペースト。最後の 'b' の上
        }
    },

    // --- カウント指定の行単位ペースト (<num>p / <num>P) ---

    { "linewise put with count (3p)",
        "fi┃rst\n"
        "second\n",
        {
            "dd", "┃second\n",
            "3p", "second\n"
                  "┃first\n"           // 最初に挿入された行の行頭
                  "first\n"
                  "first\n",
        }
    },
    { "linewise Put with count (3P)",
        "first\n"
        "sec┃ond\n",
        {
            "dd", "┃first\n",
            "3P", "┃second\n"          // 最初に挿入された行の行頭
                  "second\n"
                  "second\n"
                  "first\n",
        }
    },
    { "Basic r command",
        "a┃bc\n",
        {
            "rx", "a┃xc\n",         // 'b' を 'x' に置換（カーソルは置換した文字の上）
        }
    },
    { "r command at the end of line",
        "ab┃c\n",
        {
            "rx", "ab┃x\n",         // 行末文字 'c' を 'x' に置換
        }
    },
    { "r command with count",
        "a┃bcde\n",
        {
            "3rx", "axx┃xe\n",      // 'b', 'c', 'd' の3文字を 'x' に置換（カーソルは置換した最後の文字の上）
        }
    },
    { "r command with Enter (replace with newline)",
        "a┃bc\n",
        {
            "r\n", "a\n┃c\n",       // 'b' を改行に置換
        }
    },
    { "r command repeat with dot",
        "┃abc\n",
        {
            "rx",  "┃xbc\n",        // 1文字目を 'x' に置換
            "l.",  "x┃xc\n",        // 右に移動して '.' で同じ置換を繰り返し
        }
    },
    { "r command undo",
        "a┃bc\n",
        {
            "rx", "a┃xc\n",         // 置換
            "u",  "a┃bc\n",         // Undo で元に戻る
        }
    },
    { "r command with count undo",
        "a┃bcde\n",
        {
            "3rx", "axx┃xe\n",      // 3文字置換
            "u",   "a┃bcde\n",      // Undo で3文字とも一度に戻る
        }
    },
    { "r command multibyte character",
        "あ┃いう\n",
        {
            "rえ", "あ┃えう\n",     // マルチバイト文字の置換
        }
    },
    //----------------------------------------------------------------------
    // --- 1. 基本的な 1 文字削除 (x) の Undo / Redo ---
    { "Undo/Redo - Character delete (x)",
        "┃abc\n",
        {
            "x", "┃bc\n",  // 'a' を削除
            "u", "┃abc\n", // アンドゥで復元（カーソルは元の位置へ）
            "U", "┃bc\n"   // リドゥで再度削除
        }
    },
    // --- 2. 単語削除 (dw) の Undo / Redo ---
    { "Undo/Redo - Delete word (dw)",
        "┃foo bar baz\n",
        {
            "dw", "┃bar baz\n", // "foo " を削除
            "u",  "┃foo bar baz\n", // アンドゥで "foo " が復元
            "U",  "┃bar baz\n"      // リドゥで再び削除
        }
    },
    // --- 3. 行削除 (dd) の Undo / Redo ---
    { "Undo/Redo - Delete line (dd)",
        "line1\n┃line2\nline3\n",
        {
            "dd", "line1\n┃line3\n",      // 2行目を削除
            "u",  "line1\n┃line2\nline3\n", // アンドゥで行が復元
            "U",  "line1\n┃line3\n"       // リドゥで再び削除
        }
    },
#if 0		//	NPTF for v0.3, v0.4
    // --- 4. 行結合 (J) の Undo / Redo ---
    { "Undo/Redo - Join lines (J)",
        "┃hello\nworld\n",
        {
            "J", "hello┃ world\n", // 行結合
            "u", "┃hello\nworld\n", // アンドゥで元の2行に分割復元
            "U", "hello┃ world\n"  // リドゥで再度結合
        }
    },
#endif

    // --- 5. 複数回の連続 Undo と 連続 Redo ---
    { "Undo/Redo - Multiple steps",
        "┃abcde\n",
        {
            "x", "┃bcde\n", // 1回目削除 ('a')
            "x", "┃cde\n",  // 2回目削除 ('b')
            "x", "┃de\n",   // 3回目削除 ('c')
            "u", "┃cde\n",  // 1段階戻る
            "u", "┃bcde\n", // 2段階戻る
            "u", "┃abcde\n",// 初期状態まで戻る
            "U", "┃bcde\n", // 1段階進む
            "U", "┃cde\n",  // 2段階進む
            "U", "┃de\n"    // 3段階進む（最新へ）
        }
    },
    // --- 6. Undo 後に新しい編集を行った場合の履歴破棄（新しいブランチ） ---
    { "Undo/Redo - Branching history",
        "┃abcdef\n",
        {
            "x", "┃bcdef\n", // 'a' を削除
            "u", "┃abcdef\n", // アンドゥで戻る
            "dw", "┃\n",     // アンドゥした状態で別の編集 (行全体を単語削除)
            "U", "┃\n"       // 元の 'a' 削除のリドゥ履歴は破棄されているため変化なし
        }
    },
    // --- 7. 境界値（履歴の最古・最新での No-op） ---
    { "Undo/Redo - Initial state undo (No-op)",
        "┃initial text\n",
        {
            "u", "┃initial text\n" // 変更履歴がない状態での Undo は何も起きない
        }
    },
    { "Undo/Redo - Latest state redo (No-op)",
        "┃abc\n",
        {
            "x", "┃bc\n",
            "U", "┃bc\n" // 最新状態での Redo は何も起きない
        }
    },
    // --- 8. カウント指定 (2u, 2U) ※対応している場合 ---
    { "Undo/Redo - With count (2u, 2U)",
        "┃12345\n",
        {
            "x",  "┃2345\n", // '1' 削除
            "x",  "┃345\n",  // '2' 削除
            "2u", "┃12345\n", // 2回分まとめてアンドゥ
            "2U", "┃345\n"   // 2回分まとめてリドゥ
        }
    },
    //--------------------------------------------------------------------------
    //  検索 (/, ?, n, N)  ── SPR #1204
    { "Search forward (/) - Basic",
        "c┃at dog cat\n"
        "bird cat fish\n"
        "dog bird\n",
        {
            "/cat", "cat dog ┃cat\nbird cat fish\ndog bird\n",	// カーソル位置より後方の最初のマッチ先頭へ
            "/fish", "cat dog cat\nbird cat ┃fish\ndog bird\n",	// 続けて別パターンを検索
        }
    },
    { "Search forward (/) - Wrap around",
        "cat dog bird\n"
        "fish c┃at\n",
        {
            "/cat", "┃cat dog bird\nfish cat\n",	// 後方にマッチが無いので文書先頭に折り返す
        }
    },
    { "Search forward (/) - Not found",
        "abc┃ def\n"
        "ghi\n",
        {
            "/xyz", "abc┃ def\nghi\n",	// マッチなし：カーソルは移動しない
        }
    },
    { "Search backward (?) - Basic",
        "cat dog cat\n"
        "bird cat ┃fish\n",
        {
            "?cat", "cat dog cat\nbird ┃cat fish\n",	// カーソル位置より前方の最後のマッチ先頭へ
        }
    },
    { "Search backward (?) - Wrap around",
        "┃cat dog\n"
        "bird fish\n",
        {
            "?fish", "cat dog\nbird ┃fish\n",	// 前方にマッチが無いので文書末尾に折り返す
        }
    },
    { "Search (/) - Case insensitive",
        "d┃og\n"
        "Cat bird\n",
        {
            "/cat", "dog\n┃Cat bird\n",	// 実装は CaseInsensitiveOption 固定（大文字小文字を区別しない）
        }
    },
    { "Search (/) - Regular expression",
        "d┃og\n"
        "c4t bird\n",
        {
            "/c.t", "dog\n┃c4t bird\n",	// パターンは正規表現として解釈される
        }
    },
    { "Search (/) - Empty pattern reuses last pattern",
        "c┃at dog cat\n"
        "bird cat fish\n",
        {
            "/cat", "cat dog ┃cat\nbird cat fish\n",
            "l", "cat dog c┃at\nbird cat fish\n",
            "/", "cat dog cat\nbird ┃cat fish\n",	// 空パターンは前回パターン "cat" を再利用
        }
    },
    { "Search with count (2/) - Second match",
        "c┃at dog cat\n"
        "bird cat fish\n",
        {
            "2/cat", "cat dog cat\nbird ┃cat fish\n",	// カウント分だけマッチを進む
        }
    },
    { "Search (/) - Japanese text",
        "あ┃いう\n"
        "かきく あい\n",
        {
            "/あい", "あいう\nかきく ┃あい\n",	// マルチバイト文字の検索
        }
    },
    { "Repeat search (n/N) - After forward search",
        "c┃at dog cat\n"
        "bird cat fish\n",
        {
            "/cat", "cat dog ┃cat\nbird cat fish\n",
            "n", "cat dog cat\nbird ┃cat fish\n",	// 同方向の次のマッチへ
            "N", "cat dog ┃cat\nbird cat fish\n",	// 逆方向へ戻る
        }
    },
    { "Repeat search (n/N) - After backward search",
        "cat dog cat\n"
        "bird cat ┃fish\n",
        {
            "?cat", "cat dog cat\nbird ┃cat fish\n",
            "n", "cat dog ┃cat\nbird cat fish\n",	// 後方検索の同方向＝前のマッチへ
            "N", "cat dog cat\nbird ┃cat fish\n",	// 逆方向へ戻る
        }
    },
    { "Repeat search (n) - Wrap around",
        "c┃at dog cat\n"
        "bird\n",
        {
            "/cat", "cat dog ┃cat\nbird\n",
            "n", "┃cat dog cat\nbird\n",	// 最後のマッチから先頭のマッチへ折り返す（do_find の wrapscan 前提・要確認）
        }
    },
    { "Visual mode",
		"h┃ello\n",
		{
			"v", "h《┃e》llo\n",
			"l", "h《e┃l》lo\n",
		}
	},
	{ "Visual - select and delete (d)",
		"┃abcdef\n",
		{
			"vl", "《a┃b》cdef\n",
			"l", "《ab┃c》def\n",
			"d", "┃def\n",
		}
	},
#if 0	//	v0.3 ではNPTF, v0.4 以降で対応するはず
	{ "Visual - swap anchor (o)",
		"┃abcdef\n",
		{
			"vl", "《a┃b》cdef\n",
			"o", "《┃ab》cdef\n",
			"o", "《a┃b》cdef\n",
			"d", "┃cdef\n",
		}
	},
#endif
	{ "Visual - word select (e) and delete",
		"┃foo bar baz\n",
		{
			"ve", "《fo┃o》 bar baz\n",
			"d", "┃ bar baz\n",
		}
	},
	{ "Visual - count and delete (x)",
		"┃abcdef\n",
		{
			"v3l", "《abc┃d》ef\n",
			"x", "┃ef\n",
		}
	},
	{ "Visual - across lines (j) and delete",
		"┃ab\ncd\n",
		{
			"vj", "《ab\n┃c》d\n",
			"d", "┃d\n",
		}
	},
	{ "Visual - $ and 0",
		"abc┃def\n",
		{
			"v$", "abc《de┃f》\n",
			"0", "《┃abcd》ef\n",		// アンカーは d に固定、選択は [a..d] に戻る
			"d", "┃ef\n",
		}
	},
	{ "Visual - yank and paste",
		"┃abc def\n",
		{
			"vey", "┃abc def\n",
			"w", "abc ┃def\n",
			"p", "abc dab┃cef\n",
			//"p", "abc dab┃c ef\n",
		}
	},
	{ "Visual - change (c) and undo",		//	v0.3 #1336
		"┃abcdef\n",
		{
			"vl", "《a┃b》cdef\n",
			"l", "《ab┃c》def\n",
			"cXY", "X┃Ydef\n",		//	選択削除＋XY入力、Escで Y にスナップ
			"u", "┃abcdef\n",		//	u 1回で削除＋挿入がまるごと復元される
			"U", "XY┃def\n",		//	redo で再適用される
		}
	},
	// ------------------------------------------------------------------
	//	Visual 逆方向選択 追加分（v0.3 #1370、期待値は実 Vim 9.1 で検証済み）
	{ "Visual - backward char (h) and delete",
		"abc┃def\n",
		{
			"vh", "ab《┃cd》ef\n",	// アンカー d を含む逆方向選択
			"d", "ab┃ef\n",
		}
	},
	{ "Visual - backward word (b) and delete",
		"foo bar ┃baz\n",
		{
			"vb", "foo 《┃bar b》az\n",
			"d", "foo ┃az\n",
		}
	},
	{ "Visual - backward WORD (B) and delete",
		"aaa bbb.┃ccc\n",
		{
			"vB", "aaa 《┃bbb.c》cc\n",
			"d", "aaa ┃cc\n",
		}
	},
	{ "Visual - backward to line start (0) and delete",
		"abc┃def\n",
		{
			"v0", "《┃abcd》ef\n",
			"d", "┃ef\n",
		}
	},
	{ "Visual - backward to first non-blank (^) and delete",
		"  ab┃cd\n",
		{
			"v^", "  《┃abc》d\n",
			"d", "  ┃d\n",
		}
	},
	{ "Visual - backward yank and paste",
		"abc┃def\n",
		{
			"vh", "ab《┃cd》ef\n",
			"y", "ab┃cdef\n",	// yank 後カーソルは選択開始位置へ
			"p", "abcc┃ddef\n",
		}
	},
	{ "Visual - backward change (c) with typing",
		"abc┃def\n",
		{
			"vh", "ab《┃cd》ef\n",
			"cXY", "abX┃Yef\n",
		}
	},
	{ "Visual - backward across lines (k) and delete",
		"one\n"
		"t┃wo\n"
		"three\n",
		{
			"vk", "o《┃ne\ntw》o\nthree\n",
			"d", "o┃o\nthree\n",
		}
	},
	{ "Visual - backward count (2h) and delete (x)",
		"abcde┃f\n",
		{
			"v2h", "abc《┃def》\n",
			"x", "ab┃c\n",
		}
	},







	{ "Visual - backward find (F) and delete",
		"a.b.┃c\n",
		{
			"vF.", "a.b《┃.c》\n",
			"d", "a.┃b\n",
		}
	},
	{ "Visual - shrink selection (h) and delete",
		"┃abcdef\n",
		{
			"v2l", "《ab┃c》def\n",
			"h", "《a┃b》cdef\n",	// アンカー固定のまま選択が縮む
			"d", "┃cdef\n",
		}
	},
	{ "Visual - backward till (T) single char and delete",
		"a.b.┃c\n",
		{
			"vT.", "a.b.《┃c》\n",	// 移動量ゼロでもアンカーの1文字が選択される
			"d", "a.b┃.\n",
		}
	},
	// ------------------------------------------------------------------
	{ "dG with trailing newline (empty EOF line)",
	    "one\n"
	    "t┃wo\n"
	    "three\n",
	    {
	        "dG", "┃one\n"          // 自行から最終行まで削除。末尾の空行ブロックを含めて正しく処理されること
	    }
	},
	{ "dG on last line with trailing newline (empty EOF line)",
	    "one\n"
	    "two\n"
	    "th┃ree\n",
	    {
	        "dG", "one\n"
	              "┃two\n"          // 最終行のみ削除され、カーソルは直前行の行頭へ
	    }
	},
	{ "dG on last line from line head with trailing newline (empty EOF line)",
	    "one\n"
	    "two\n"
	    "┃three\n",
	    {
	        "dG", "one\n"
	              "┃two\n"          // 最終行の先頭からでも最終行が削除され、カーソルは直前行の行頭へ
	    }
	},
	{ "dG on last indented line from first non-blank with trailing newline (empty EOF line)",
	    "one\n"
	    "two\n"
	    "  ┃three\n",
	    {
	        "dG", "one\n"
	              "┃two\n"          // 字下げした最終行でも、最初の非空白文字位置から最終行が削除されること
	    }
	},
	// ------------------------------------------------------------------
	// 末尾改行なし文書 × オペレータ（#1207）
	// ------------------------------------------------------------------
	{ "No trailing newline - dd on middle line",
	    "one\n"
	    "t┃wo\n"
	    "three",
	    {
	        "dd", "one\n"
	              "┃three"          // 中間行を削除しても末尾改行なしは維持される
	    }
	},
	{ "No trailing newline - D on last line",
	    "first\n"
	    "sec┃ond",
	    {
	        "D", "first\n"
	             "se┃c"             // 行末まで削除、カーソルは残った最終文字へ
	    }
	},
	{ "No trailing newline - dw on last word",
	    "first\n"
	    "foo ┃bar",
	    {
	        "dw", "first\n"
	              "foo┃ "           // 最後の単語を削除（削除対象の改行は存在しない）
	    }
	},
	{ "No trailing newline - dw across newline into last line",
	    "ab┃c\n"
	    "def",
	    {
	        "dw", "a┃b\ndef"
	    }
	},
	// 演算子＋大文字モーション（v0.3 #1366、#1364 の再発防止。期待値は実 Vim 9.1 で検証済み）
	{ "Delete WORD (dW) - Basic",
	    "┃abc def ghi\n",
	    {
	        "dW", "┃def ghi\n", // "abc " を削除、カーソルは "def" の先頭へ
	        "dW", "┃ghi\n"      // "def " を削除、カーソルは "ghi" の先頭へ
	    }
	},
	{ "Delete WORD (dW) - WORD with symbols",
	    "┃foo-bar.baz qux xyz\n",
	    {
	        "dW", "┃qux xyz\n", // 記号を含む "foo-bar.baz " を1つのWORDとして削除
	        "dW", "┃xyz\n"       // "qux " を削除
	    }
	},
	{ "Delete to end of WORD (dE) - Basic",
	    "┃abc def ghi\n",
	    {
	        "dE", "┃ def ghi\n", // "abc" を削除（空白は残る）
	        "dE", "┃ ghi\n"      // 先頭の空白＋"def" を削除
	    }
	},
	{ "Delete to end of WORD (dE) - WORD with symbols",
	    "┃foo-bar.baz qux\n",
	    {
	        "dE", "┃ qux\n" // "foo-bar.baz" 全体を1つのWORDとして削除（空白は残る）
	    }
	},
	{ "Delete WORD backwards (dB) - Basic",
	    "abc def ┃ghi\n",
	    {
	        "dB", "abc ┃ghi\n", // "def " を削除、カーソルは "ghi" の先頭へ
	        "dB", "┃ghi\n"      // "abc " を削除
	    }
	},
	{ "Delete WORD backwards (dB) - WORD with symbols",
	    "foo-bar.baz ┃qux\n",
	    {
	        "dB", "┃qux\n" // "foo-bar.baz " を1つのWORDとして削除
	    }
	},
	{ "Change WORD (cW) - Basic",
	    "┃abc def ghi\n",
	    {
	        "cW", "┃ def ghi\n" // "abc" のみを削除（空白は残る）
	    }
	},
	//----------------------------------------------------------------------
	// 演算子＋モーション追加分（v0.3 #1368、期待値は実 Vim 9.1 で検証済み）
	{ "Delete word backwards (db) - Basic",
	    "abc def ┃ghi\n",
	    {
	        "db", "abc ┃ghi\n", // "def " を削除、カーソルは "ghi" の先頭へ
	        "db", "┃ghi\n"      // "abc " を削除
	    }
	},
	{ "Delete word backwards (db) - From middle of word",
	    "abc de┃f ghi\n",
	    {
	        "db", "abc ┃f ghi\n" // "de" を削除（単語の途中から先頭まで）
	    }
	},
	{ "Delete word backwards (db) - Punctuation and symbols",
	    "foo.bar ┃baz\n",
	    {
	        "db", "foo.┃baz\n" // "bar " を削除（"." は別単語として残る）
	    }
	},
	{ "Change word backwards (cb) - Basic",
	    "abc def ┃ghi\n",
	    {
	        "cb", "abc┃ ghi\n" // "def " を削除、カーソルは削除位置の直前へ
	    }
	},
	{ "Change word backwards (cb) - With typing",
	    "abc def ┃ghi\n",
	    {
	        "cbxyz", "abc xy┃zghi\n" // "def " を削除し "xyz" を挿入
	    }
	},
	{ "Change to end of word (ce) - Basic",
	    "┃abc def ghi\n",
	    {
	        "ce", "┃ def ghi\n" // "abc" を削除（空白は残る）。cw と同じ結果
	    }
	},
	{ "Change to end of word (ce) - From middle of word",
	    "he┃llo world\n",
	    {
	        "ce", "h┃e world\n" // "llo" を削除。cw と同じ結果
	    }
	},
	{ "Change to end of word (ce) - Punctuation and symbols",
	    "┃foo->bar = 1;\n",
	    {
	        "ce", "┃->bar = 1;\n" // "foo" のみを削除
	    }
	},
	{ "Yank word backwards (yb) - Paste after cursor",
	    "abc def ┃ghi\n",
	    {
	        "yb", "abc ┃def ghi\n",     // "def " がヤンクされ、カーソルはヤンク開始位置へ移動
	        "p",  "abc ddef┃ ef ghi\n"  // カーソルはペーストした最終文字（空白）へ
	    }
	},
	{ "Yank word backwards (yb) - Punctuation and symbols",
	    "foo.bar ┃baz\n",
	    {
	        "yb", "foo.┃bar baz\n",     // "bar " がヤンクされ、カーソルはヤンク開始位置へ移動
	        "p",  "foo.bbar┃ ar baz\n"  // カーソルはペーストした最終文字（空白）へ
	    }
	},
	{ "Delete to line start (d0) - Basic",
	    "abc def ┃ghi\n",
	    {
	        "d0", "┃ghi\n" // 行頭からカーソル直前まで（"abc def "）を削除
	    }
	},
	{ "Change to line start (c0) - With typing",
	    "abc def ┃ghi\n",
	    {
	        "c0xyz", "xy┃zghi\n" // "abc def " を削除し "xyz" を挿入
	    }
	},
	{ "Yank to line start (y0) - Paste after cursor",
	    "abc ┃def ghi\n",
	    {
	        "y0", "┃abc def ghi\n",     // "abc " がヤンクされ、カーソルは行頭へ移動
	        "p",  "aabc┃ bc def ghi\n"  // カーソルはペーストした最終文字（空白）へ
	    }
	},
	{ "Delete to first line (dgg) - From middle line",
	    "one\n"
	    "tw┃o\n"
	    "three\n"
	    "four\n",
	    {
	        "dgg", "┃three\n"
	               "four\n" // 1〜2行目を行単位で削除、カーソルは残った先頭行の行頭へ
	    }
	},
	{ "Delete to first line (dgg) - From third line",
	    "one\n"
	    "two\n"
	    "thr┃ee\n"
	    "four\n",
	    {
	        "dgg", "┃four\n" // 1〜3行目を行単位で削除
	    }
	},
	{ "Yank to last line (yG) - Paste below",
	    "┃one\n"
	    "two\n"
	    "three\n",
	    {
	        "yG", "┃one\n"
	              "two\n"
	              "three\n",       // テキスト・カーソル不変（1〜3行目が行単位でヤンクされる）
	        "G",  "one\n"
	              "two\n"
	              "┃three\n",
	        "p",  "one\n"
	              "two\n"
	              "three\n"
	              "┃one\n"
	              "two\n"
	              "three\n"        // 最終行の下に行単位で貼り付け
	    }
	},
	{ "Delete to end of word (de) - Repeated",
	    "┃abc def ghi\n",
	    {
	        "de", "┃ def ghi\n", // "abc" を削除（空白は残る）
	        "de", "┃ ghi\n"      // 先頭の空白＋"def" を削除
	    }
	},
//
	{ "Change WORD (cW) - WORD with symbols",
	    "┃foo-bar.baz qux\n",
	    {
	        "cWxyz", "xy┃z qux\n" // "foo-bar.baz" を削除し "xyz" を挿入
	    }
	},
	{ "Change to end of WORD (cE) - Basic",
	    "┃abc def ghi\n",
	    {
	        "cE", "┃ def ghi\n" // "abc" のみを削除（空白は残る）
	    }
	},
	{ "Change to end of WORD (cE) - WORD with symbols",
	    "┃foo-bar.baz qux\n",
	    {
	        "cExyz", "xy┃z qux\n" // "foo-bar.baz" を削除し "xyz" を挿入
	    }
	},
	{ "Change WORD backwards (cB) - Basic",
	    "abc def ┃ghi\n",
	    {
	        "cB", "abc┃ ghi\n" // "def " を削除、カーソルは削除位置へ
	    }
	},
	{ "Change WORD backwards (cB) - With typing",
	    "abc def ┃ghi\n",
	    {
	        "cBxyz", "abc xy┃zghi\n" // "def " を削除し "xyz" を挿入
	    }
	},
	{ "Yank WORD (yW) - Paste after cursor",
	    "┃foo bar\n",
	    {
	        "yW", "┃foo bar\n",     // テキスト・カーソル不変（"foo " がヤンクされる）
	        "W",  "foo ┃bar\n",
	        "p",  "foo bfoo┃ ar\n"  // カーソルはペーストした最終文字（空白）へ
	    }
	},
	{ "Yank WORD (yW) - WORD with symbols",
	    "┃foo-bar baz\n",
	    {
	        "yW", "┃foo-bar baz\n",        // "foo-bar " がヤンクされる（yw なら "foo" のみ）
	        "W",  "foo-bar ┃baz\n",
	        "p",  "foo-bar bfoo-bar┃ az\n" // カーソルはペーストした最終文字（空白）へ
	    }
	},
	{ "Yank to end of WORD (yE) - Paste after cursor",
	    "┃foo bar\n",
	    {
	        "yE", "┃foo bar\n",     // テキスト不変（"foo" がヤンクされる）
	        "W",  "foo ┃bar\n",
	        "p",  "foo bfo┃oar\n"   // カーソルはペーストした最終文字へ
	    }
	},
	{ "Yank to end of WORD (yE) - WORD with symbols",
	    "┃foo-bar baz\n",
	    {
	        "yE", "┃foo-bar baz\n",        // "foo-bar" がヤンクされる
	        "W",  "foo-bar ┃baz\n",
	        "p",  "foo-bar bfoo-ba┃raz\n"  // カーソルはペーストした最終文字へ
	    }
	},
	{ "Yank WORD backwards (yB) - Paste after cursor",
	    "abc def ┃ghi\n",
	    {
	        "yB", "abc ┃def ghi\n",     // "def " がヤンクされ、カーソルはヤンク開始位置（"def" の先頭）へ移動
	        "p",  "abc ddef┃ ef ghi\n"  // カーソルはペーストした最終文字（空白）へ
	    }
	},
	{ "Yank WORD backwards (yB) - WORD with symbols",
	    "foo-bar.baz ┃qux\n",
	    {
	        "yB", "┃foo-bar.baz qux\n",        // "foo-bar.baz " がヤンクされ、カーソルは先頭へ移動
	        "p",  "ffoo-bar.baz┃ oo-bar.baz qux\n" // カーソルはペーストした最終文字（空白）へ
	    }
	},
	{ "No trailing newline - x on last character",
	    "first\n"
	    "secon┃d",
	    {
	        "x", "first\n"
	             "seco┃n"           // 文書の最終文字を削除、カーソルは新しい最終文字へ
	    }
	},
	{ "No trailing newline - dd last line and p",
	    "first\n"
	    "sec┃ond",
	    {
	        "dd", "┃first\n",       // 最終行を削除
	        "p", "first\n"
	             "┃second\n"        // 行ペーストで最終行が復元される（#1694: ヤンク末尾に改行を保証）
	    }
	},
	{ "No trailing newline - undo after dd on last line",
	    "first\n"
	    "sec┃ond",
	    {
	        "dd", "┃first\n",       // 最終行を削除
	        "u", "first\n"
	             "┃second"          // Undo で末尾改行なしの状態が正確に復元される
	    }
	},
	{ "No trailing newline - undo after dd on last line (indented)",
	    "first\n"
	    "  sec┃ond",
	    {
	        "dd", "┃first\n",       // 最終行を削除
	        "u", "first\n"
	             "  ┃second"          // Undo で末尾改行なしの状態が正確に復元される
	    }
	},
	{ "No trailing newline - dG to end of document",
	    "one\n"
	    "t┃wo\n"
	    "three",
	    {
	        "dG", "┃one\n"          // 自行から文書末尾まで削除
	    }
	},
	{ "No trailing newline - cw on last word",
	    "first\n"
	    "foo ┃bar",
	    {
	        "cwxyz", "first\n"
	                 "foo xy┃z"     // 最後の単語を変更
	    }
	},
	{ "No trailing newline - >> on last line",
	    "first\n"
	    "sec┃ond",
	    {
	        ">>", "first\n"
	              "  ┃second"       // 半角スペース2個挿入、カーソルは最初の非空白文字へ
	    }
	},
	{ "No trailing newline - yy on last line and p on first line",
	    "first\n"
	    "sec┃ond",
	    {
	        "yy", "first\n"
	              "sec┃ond",        // ヤンクのみ（変化なし）
	        "k", "fir┃st\n"
	             "second",          // 1行目の同じ列へ
	        "p", "first\n"
	             "┃second\n"
	             "second"           // 1行目の下に最終行がペーストされる
	    }
	},
	{ "No trailing newline - G and gg",
	    "┃one\n"
	    "two\n"
	    "three",
	    {
	        "G", "one\n"
	             "two\n"
	             "┃three",          // 最終行（改行なし）の行頭へ
	        "gg", "┃one\n"
	              "two\n"
	              "three"           // 先頭行へ戻る
	    }
	},
	// 演算子＋f/t 追加分（v0.3 #1369、期待値は実 Vim 9.1 で検証済み）
	{ "Delete by find (df) - Basic",
	    "┃abc.def.ghi\n",
	    {
	        "df.", "┃def.ghi\n" // "abc." を削除（対象文字を含む）
	    }
	},
	{ "Delete till (dt) - Basic",
	    "┃abc.def.ghi\n",
	    {
	        "dt.", "┃.def.ghi\n" // "abc" を削除（対象文字は残る）
	    }
	},
	{ "Delete by find (df) - With count",
	    "┃a.b.c.d\n",
	    {
	        "d2f.", "┃c.d\n" // 2つ目の "." まで削除
	    }
	},
	{ "Delete by find (df) - From middle of line",
	    "abc.┃def.ghi\n",
	    {
	        "df.", "abc.┃ghi\n" // "def." を削除
	    }
	},
	{ "Change by find (cf) - With typing",
	    "┃abc.def\n",
	    {
	        "cf.X", "┃Xdef\n" // "abc." を削除し "X" を挿入
	    }
	},
	{ "Change till (ct) - With typing",
	    "┃abc.def\n",
	    {
	        "ct.XY", "X┃Y.def\n" // "abc" を削除し "XY" を挿入
	    }
	},
	{ "Yank by find (yf) - Paste after cursor char",
	    "┃abc.def\n",
	    {
	        "yf.", "┃abc.def\n", // "abc." をヤンク、カーソルは不動
	        "p",  "aabc┃.bc.def\n" // カーソル文字の直後にペースト
	    }
	},
	{ "Delete by find backwards (dF) - Basic",
	    "abc.de┃f\n",
	    {
	        "dF.", "abc┃f\n" // ".de" を削除（対象文字を含み、カーソル文字は残る）
	    }
	},
	{ "Delete by find backwards (dF) - Adjacent target",
	    "abc.┃def\n",
	    {
	        "dF.", "abc┃def\n" // "." のみを削除
	    }
	},
	{ "Delete till backwards (dT) - Basic",
	    "abc.de┃f\n",
	    {
	        "dT.", "abc.┃f\n" // "de" を削除（対象文字もカーソル文字も残る）
	    }
	},
	{ "Change by find backwards (cF) - No typing",
	    "abc.de┃f\n",
	    {
	        "cF.", "ab┃cf\n" // ".de" を削除、カーソルは削除位置の直前へ
	    }
	},
	{ "Yank till backwards (yT) - Paste",
	    "abc.de┃f\n",
	    {
	        "yT.", "abc.┃def\n", // "de" をヤンク、カーソルはヤンク開始位置へ
	        "p",   "abc.dd┃eef\n"
	    }
	},
	{ "Change by find (cf) - Failed find is no-op",
	    "┃abc def\n",
	    {
	        "cfz", "┃abc def\n", // 対象が無いので何も起きない（挿入モードにも入らない）
	        "x",   "┃bc def\n"   // 通常モードのままであることの確認
	    }
	},
	{ "Delete by find backwards (dF) - Failed find is no-op",
	    "abc de┃f\n",
	    {
	        "dFz", "abc de┃f\n",
	        "x",   "abc d┃e\n"
	    }
	},
	{ "Delete till (dt) - Adjacent target",
	    "┃a.c\n",
	    {
	        "dt.", "┃.c\n" // "a" を削除（対象が直後でも1文字消える）
	    }
	},
	{ "Delete by repeat find (d;) - Repeat twice",
	    "┃a.b.c\n",
	    {
	        "f.", "a┃.b.c\n",
	        "0",  "┃a.b.c\n",
	        "d;", "┃b.c\n",
	        "d;", "┃c\n"
	    }
	},
	{ "Delete by find (df) - Target on other line is no-op",
	    "┃abc\n"
	    "def\n",
	    {
	        "dff", "┃abc\n"
	               "def\n" // f は行内のみ検索するので対象なし
	    }
	},
	{ "Yank by find backwards (yF) - Paste",
	    "abc.de┃f\n",
	    {
	        "yF.", "abc┃.def\n", // ".de" をヤンク、カーソルはヤンク開始位置へ
	        "p",   "abc..d┃edef\n"
	    }
	},
	{ "Change till backwards (cT) - With typing",
	    "abc.de┃f\n",
	    {
	        "cT.X", "abc.┃Xf\n" // "de" を削除し "X" を挿入
	    }
	},
	{ "Delete by find backwards (dF) - With count",
	    "a.b.┃c\n",
	    {
	        "d2F.", "a┃c\n" // 後方2つ目の "." まで削除
	    }
	},
	//	挿入系ドットリピート・undo 単位 追加分（v0.3 #1371、期待値は実 Vim 9.1 で検証済み）
	{ "Insert repeat (.) - Basic",
		"┃ab\n"
		"cd\n",
		{
			"ix", "┃xab\ncd\n",
			"j", "xab\n┃cd\n",
			".", "xab\n┃xcd\n",
		}
	},
	{ "Insert repeat (.) - Count insert (3i)",
		"┃\n",
		{
			"3ia", "aa┃a\n",
			".", "aaaa┃aa\n",	// 元のカウントごと繰り返す
		}
	},
	{ "Insert repeat (.) - Count override (2.)",
		"┃ab\n",
		{
			"ix", "┃xab\n",
			"2.", "x┃xxab\n",
		}
	},
	{ "Insert repeat (.) - Append (a)",
		"┃ab\n"
		"cd\n",
		{
			"ax", "a┃xb\ncd\n",
			"j", "axb\nc┃d\n",
			".", "axb\ncd┃x\n",
		}
	},
	{ "Insert repeat (.) - Change with typing (ce)",
		"┃foo bar\n"
		"baz qux\n",
		{
			"ceXY", "X┃Y bar\nbaz qux\n",
			"j", "XY bar\nb┃az qux\n",
			".", "XY bar\nbX┃Y qux\n",
		}
	},
	{ "Insert with newline - Single undo unit",
		"┃\n",
		{
			"iab\ncd", "ab\nc┃d\n",
			"u", "┃\n",	// 改行を含む挿入も u 1回で戻る
			"U", "ab\nc┃d\n",	// redo のカーソルは挿入文字列の直後。ただし行末に達する場合は最後の文字の上（現行仕様）
		}
	},
	{ "Undo units - Two insert sessions (different lines)",
		"┃ab\n"
		"cd\n",
		{
			"ix", "┃xab\ncd\n",
			"j", "xab\n┃cd\n",
			"iy", "xab\n┃ycd\n",
			"u", "xab\n┃cd\n",	// 2回目の挿入だけ戻る
			"u", "┃ab\ncd\n",
		}
	},
	{ "Undo units - Two insert sessions (same line)",
		"┃\n",
		{
			"ia", "┃a\n",
			"Ab", "a┃b\n",
			"u", "┃a\n",	// 同一行でも挿入セッションごとに undo 単位が分かれる
			"u", "┃\n",
		}
	},
	{ "Empty insert - Overwrites dot repeat",
		"┃ab\n",
		{
			"ix", "┃xab\n",
			"i", "┃xab\n",	// 空の挿入（何も入れず Esc）
			".", "┃xab\n",	// 最後の変更が空の挿入になるため . は無動作（Vim 実測）
		}
	},
	{ "Empty insert - No undo step",
		"┃ab\n",
		{
			"ix", "┃xab\n",
			"i", "┃xab\n",
			"u", "┃ab\n",	// 空の挿入は undo 単位を作らず、x の挿入が戻る
		}
	},
	{ "Insert repeat (.) - Open line (o)",
		"┃one\n"
		"two\n",
		{
			"oabc", "one\nab┃c\ntwo\n",
			".", "one\nabc\nab┃c\ntwo\n",
		}
	},
	//
		{ "Fold (za) - Fold and unfold a section (v0.3 #1419)",
		"┃# Sec\n"
		"body1\n"
		"body2\n"
		"# Sec2\n"
		"tail\n",
		{
			"za", "┃# Sec\n# Sec2\ntail\n",	//	折り畳まれて body1, body2 が見えなくなる
			"za", "┃# Sec\nbody1\nbody2\n# Sec2\ntail\n",	//	展開されて再び見える
		}
	},
	{ "Fold (za) - Nested headings fold together (v0.3 #1419)",
		"┃# H1\n"
		"body1\n"
		"## H2\n"
		"body2\n"
		"# H1b\n"
		"tail\n",
		{
			"za", "┃# H1\n# H1b\ntail\n",	//	子見出しごと折り畳まれる
			"za", "┃# H1\nbody1\n## H2\nbody2\n# H1b\ntail\n",	//	子見出しごと展開される
		}
	},
	{ "Fold (za) - Inner fold survives outer unfold (v0.3 #1419)",
		"# H1\n"
		"body1\n"
		"┃## H2\n"
		"body2\n"
		"# H1b\n"
		"tail\n",
		{
			"za", "# H1\nbody1\n┃## H2\n# H1b\ntail\n",	//	H2 を折り畳む（body2 が見えなくなる）
			"gg", "┃# H1\nbody1\n## H2\n# H1b\ntail\n",	//	先頭へ。body2 は見えないまま
			"za", "┃# H1\n# H1b\ntail\n",	//	H1 を折り畳む
			"za", "┃# H1\nbody1\n## H2\n# H1b\ntail\n",	//	H1 を展開しても body2 は見えないまま（H2 の折り畳みが残る）
		}
	},
	{ "Fold (zc/zo) - Close and open (v0.3 #1419)",
		"┃# Sec\n"
		"body1\n"
		"# Sec2\n"
		"tail\n",
		{
			"zc", "┃# Sec\n# Sec2\ntail\n",
			"zc", "┃# Sec\n# Sec2\ntail\n",	//	既に折り畳まれている：変化なし
			"zo", "┃# Sec\nbody1\n# Sec2\ntail\n",
			"zo", "┃# Sec\nbody1\n# Sec2\ntail\n",	//	既に展開されている：変化なし
		}
	},
	{ "Fold (za) - On a body line does nothing (v0.3 #1419)",
		"# Sec\n"
		"bo┃dy1\n"
		"# Sec2\n"
		"tail\n",
		{
			"za", "# Sec\nbo┃dy1\n# Sec2\ntail\n",	//	非見出し行では何も折り畳まれない
		}
	},
	{ "Fold (za) - Heading without a section does nothing (v0.3 #1419)",
		"┃# H1\n"
		"# H2\n"
		"body\n",
		{
			"za", "┃# H1\n# H2\nbody\n",	//	直後が同レベル見出しで、折り畳む範囲が無い
		}
	},
	{ "Fold (zM/zR) - Fold all and unfold all (v0.3 #1419)",
		"┃# H1\n"
		"body1\n"
		"# H2\n"
		"body2",
		{
			"zM", "┃# H1\n# H2",
			"zR", "┃# H1\nbody1\n# H2\nbody2",
		}
	},
	{ "Search (/) - Match in folded region unfolds (v0.3 #1416)",
		"┃# Sec\n"
		"needle line\n"
		"body\n"
		"# Sec2\n"
		"tail\n",
		{
			"za", "┃# Sec\n# Sec2\ntail\n",	//	折り畳み。needle line は見えない
			"/needle", "# Sec\n┃needle line\nbody\n# Sec2\ntail\n",	//	マッチ行が展開され、カーソルはマッチ先頭
		}
	},
#endif
//	ex commands
#if 1
    { "Ex Range - Absolute Line Number (:num)",
        "line 1\nli┃ne 2\nline 3\nline 4\n",
        {
            ":3", "line 1\nline 2\n┃line 3\nline 4\n", // 3行目の行頭へジャンプ
            ":1", "┃line 1\nline 2\nline 3\nline 4\n"  // 1行目の行頭へジャンプ
        }
    },
    { "Ex Range - Current Line (:.)",
        "line 1\nli┃ne 2\nline 3\n",
        {
            ":.", "line 1\n┃line 2\nline 3\n" // カレント行（2行目）の行頭へジャンプ
        }
    },
    { "Ex Range - End of File (:$ and :%)",
        "line 1\nli┃ne 2\nline 3\n",
        {
            ":$", "line 1\nline 2\n┃line 3\n", // 最終行（3行目）へジャンプ
            ":%", "line 1\nline 2\n┃line 3\n"  // 全行。範囲のみ指定時は、最後の行（3行目）へジャンプ
        }
    },
    { "Ex Range - Relative Offsets (:+-)",
        "line 1\nline 2\nli┃ne 3\nline 4\nline 5\n",
        {
            ":+2", "line 1\nline 2\nline 3\nline 4\n┃line 5\n", // '.' 省略の相対移動。現在行(3) + 2 = 5行目へ
            ":-3", "line 1\n┃line 2\nline 3\nline 4\nline 5\n", // 現在行(5) - 3 = 2行目へ
            ":-",  "┃line 1\nline 2\nline 3\nline 4\nline 5\n"  // 数値省略時は -1。現在行(2) - 1 = 1行目へ
        }
    },
    { "Ex Range - Forward Pattern Search (:/pat/)",
        "line 1\nline 2 (TODO)\nli┃ne 3\nline 4 (TODO)\nline 5\n",
        {
            // 3行目以降で、最初にマッチする行（4行目）へジャンプ
            ":/TODO/", "line 1\nline 2 (TODO)\nline 3\n┃line 4 (TODO)\nline 5\n" 
        }
    },
    { "Ex Range - Backward Pattern Search (:?pat?)",
        "line 1\nline 2 (TODO)\nline 3\nli┃ne 4 (TODO)\nline 5\n",
        {
            // 4行目より前で、最初にマッチする行（2行目）へジャンプ
            ":?TODO?", "line 1\n┃line 2 (TODO)\nline 3\nline 4 (TODO)\nline 5\n" 
        }
    },
    { "Ex Range - Semicolon Separator (:;)",
        "line 1\nli┃ne 2\nline 3\nline 4\nline 5\n",
        {
            // セミコロン区切り：'1' で一度カレント行が1行目に更新され、そこから '+2' されて3行目へジャンプ
            ":1;+2", "line 1\nline 2\n┃line 3\nline 4\nline 5\n" 
        }
    },
#endif
#if 1
    { "Ex Delete - Current Line (:d)",
        "line 1\nli┃ne 2\nline 3\n",
        {
            ":d", "line 1\n┃line 3\n" // 範囲省略時はカレント行（2行目）を削除。カーソルは次の行の先頭へ
        }
    },
    { "Ex Delete - Specific Line (:1d)",
        "line 1\nli┃ne 2\nline 3\n",
        {
            ":1d", "┃line 2\nline 3\n" // 指定した1行目を削除。カーソルは新しい1行目（元2行目）の先頭へ
        }
    },
    { "Ex Delete - Range (:1,2d)",
        "line 1\nline 2\nli┃ne 3\n",
        {
            ":1,2d", "┃line 3\n" // 1〜2行目を一括削除。カーソルは残った3行目の先頭へ
        }
    },
    { "Ex Delete - Whole Document (:%d)",
        "line 1\nli┃ne 2\nline 3\n",
        {
            //":%d", "┃\n" // バッファ全体のすべての行を削除。Vimの仕様として、中身のない空行が1行だけ残る
            ":%d", "┃" // バッファ全体のすべての行を削除。viMarkdown はすべて消える
        }
    },
    { "Ex Delete - To EOF (:.,$d)",
        "line 1\nli┃ne 2\nline 3\n",
        {
            ":.,$d", "┃line 1\n" // カレント行（2行目）から最終行（3行目）まで削除。下に行がないため、カーソルは1行目へ
        }
    },
#endif
    { "Ex Substitute - Current Line (:s)",
	    "┃foo foo\nbar\n",
	    {
	        ":s/foo/baz/", "┃baz foo\nbar\n" // カレント行の最初のマッチのみ置換
	    }
	},
	{ "Ex Substitute - Global Flag (:s/g)",
	    "┃foo foo foo\nbar\n",
	    {
	        ":s/foo/baz/g", "┃baz baz baz\nbar\n" // 行内の全マッチを置換
	    }
	},
	{ "Ex Substitute - Range (:1,2s)",
	    "apple\napple\n┃apple\n",
	    {
	        ":1,2s/apple/orange/", "orange\n┃orange\napple\n" // 1〜2行目のみ置換。カーソルは最後に変更された行（2行目）の先頭へ
	    }
	},
	{ "Ex Substitute - Whole Document (:%s)",
	    "┃x x\nx x\n",
	    {
	        ":%s/x/y/g", "y y\n┃y y\n" // 全行の全マッチを置換。カーソルは最終行の先頭へ
	    }
	},
	{ "Ex Substitute - Whole Match (&)",
	    "┃hello world\n",
	    {
	        ":s/world/[&]/", "┃hello [world]\n" // & はマッチ全体に展開される
	    }
	},
	{ "Ex Substitute - Capture Groups",
	    "┃ab cd\n",
	    {
	        ":s/(a)(b)/\\2\\1/", "┃ba cd\n" // キャプチャグループの入れ替え（パターンはQt正規表現式）
	    }
	},
	{ "Ex Substitute - No Match",
	    "abc\nd┃ef\n",
	    {
	        ":s/zzz/yyy/", "abc\nd┃ef\n" // マッチなし：テキスト・カーソルとも不変
	    }
	},
	{ "Ex Substitute - Alternate Delimiter (#)",
	    "┃a/b\n",
	    {
	        ":s#/#_#", "┃a_b\n" // デリミタに # を使用
	    }
	},
	{ "Ex Global - Delete (:g/pat/d)",
	    "┃keep\nTODO a\nkeep2\nTODO b\n",
	    {
	        ":g/TODO/d", "keep\n┃keep2\n" // マッチした行を全て削除。カーソルは残った最終行の先頭へ
	    }
	},
	{ "Ex Global - Range (:2,3g/pat/d)",
	    "┃a x\nb x\nc x\nd x\n",
	    {
	        ":2,3g/x/d", "a x\n┃d x\n" // 範囲内（2〜3行目）のマッチ行のみ削除
	    }
	},
	{ "Ex Global - Substitute (:g/pat/s)",
	    "┃foo a\nbar\nfoo b\n",
	    {
	        ":g/foo/s/foo/baz/", "baz a\nbar\n┃baz b\n" // マッチした行にだけ置換を適用
	    }
	},
	{ "Ex Global - No Match",
	    "┃abc\ndef\n",
	    {
	        ":g/zzz/d", "┃abc\ndef\n" // マッチなし：不変
	    }
	},
	{ "Ex Range - Trailing backslash does not crash (#1449)",
	    "line 1\nli┃ne 2\nline 3\n",
	    {
	        ":/\\", "line 1\nli┃ne 2\nline 3\n",
	        ":?a\\", "line 1\nli┃ne 2\nline 3\n"
	    }
	},
	{ "Ex Range - Pattern not found aborts command (#1450)",
	    "line 1\nli┃ne 2\nline 3\nline 4\nline 5\n",
	    {
	        ":/NO_SUCH_PAT/d", "line 1\nli┃ne 2\nline 3\nline 4\nline 5\n",
	        ":/NO_SUCH_PAT/+2d", "line 1\nli┃ne 2\nline 3\nline 4\nline 5\n"
	    }
	},
	{ "Ex Substitute - Undo via UndoMgr (#1451)",
	    "┃hello world\nhello again\n",
	    {
	        "iX", "┃Xhello world\nhello again\n",
	        ":%s/hello/goodbye_cruel/", "Xgoodbye_cruel world\n┃goodbye_cruel again\n",
	        "u", "┃Xhello world\nhello again\n",
	        "u", "┃hello world\nhello again\n"
	    }
	},
	// ------------------------------------------------------------------
	//	優先度高テスト拡充（Gemini 提案）
	// ------------------------------------------------------------------
	{ "Empty document - Motions are safe no-ops",
	    "┃",
	    {
	        "h", "┃", "l", "┃", "j", "┃", "k", "┃",
	        "w", "┃", "b", "┃", "e", "┃",
	        "0", "┃", "^", "┃", "$", "┃", "G", "┃", "gg", "┃"
	    }
	},
	{ "Empty document - Edits and Ex are safe no-ops",
	    "┃",
	    {
	        "x", "┃", "X", "┃", "dd", "┃", "D", "┃", "dw", "┃",
	        "J", "┃", "~", "┃", "<<", "┃", "rx", "┃", "u", "┃",
	        "p", "┃", "P", "┃", "/a", "┃", ":d", "┃", ":s/a/b/", "┃", ":%s/a/b/g", "┃"
	    }
	},
	{ "Repeat till (t/T with ; and ,) - Adjacent target advances",
	    "┃a.b.c.d\n",
	    {
	        "t.", "┃a.b.c.d\n",		// 既に '.' の1つ手前 'a' に留まる
	        ";",  "a.┃b.c.d\n",		// ; は現在地直後の '.' を越えて次の '.' の手前 'b' へ進む
	        ";",  "a.b.┃c.d\n",		// さらに次の '.' の手前 'c' へ
	        ",",  "a.┃b.c.d\n",		// 逆方向（T. 相当）で前の '.' の直後 'b' へ
	        ",",  "a.┃b.c.d\n"		// 左にこれ以上 '.' は進めない（先頭 'a' の左に '.' なし）
	    }
	},
	{ "Repeat till backwards (T with ; and ,)",
	    "a.b.c.┃d\n",
	    {
	        "T.", "a.b.c.┃d\n",		// 既に '.' の直後 'd' に留まる
	        ";",  "a.b.┃c.d\n",		// ; は左の '.' を越えてその前の '.' の直後 'c' へ
	        ";",  "a.┃b.c.d\n",		// さらに前の '.' の直後 'b' へ
	        ",",  "a.b.┃c.d\n"		// 逆方向（t. 相当）で次の '.' の手前 'c' へ
	    }
	},
	{ "Ex Substitute - Zero-width anchors (^ and $) and empty replacement",
	    "┃foo\nbar\n",
	    {
	        ":s/^/pre_/",   "┃pre_foo\nbar\n",
	        ":s/$/_suf/",   "┃pre_foo_suf\nbar\n",
	        ":%s/^/  /g",   "  pre_foo_suf\n  ┃bar\n",
	        ":1s/pre_//g",  "  ┃foo_suf\n  bar\n"
	    }
	},
	{ "Ex Global - Undo (:g/pat/s and :g/pat/d)",
	    "┃foo 1\nkeep\nfoo 2\n",
	    {
	        ":g/foo/s/foo/bar/", "bar 1\nkeep\n┃bar 2\n",
	        "u",                 "┃foo 1\nkeep\nfoo 2\n",
	        ":g/foo/d",          "┃keep\n",
	        "u",                 "foo 1\nkeep\n┃foo 2\n"
	    }
	},
	{ "Ex Range - Out-of-bounds line numbers (:0, :999, :1,999d)",
	    "line 1\nli┃ne 2\nline 3\n",
	    {
	        ":0",      "┃line 1\nline 2\nline 3\n",
	        ":999",    "line 1\nline 2\n┃line 3\n",
	        ":2,999d", "┃line 1\n"
	    }
	},
	// ------------------------------------------------------------------
	//	対称性・Markdown固有テスト拡充（Muse 提案 / #1748）
	// ------------------------------------------------------------------
	{ "Delete to first non-blank (d^)",
	    "  abc┃def\n",
	    {
	        "d^", "  ┃def\n",
	        "d^", "  ┃def\n",	// 既に最初の非空白文字にいる場合は不変
	        "u",  "  abc┃def\n"
	    }
	},
	{ "Change to EOF (cG)",
	    "line 1\nli┃ne 2\nline 3\n",
	    {
	        "cGNEW", "line 1\nNE┃W\n"
	    }
	},
	{ "Change to top of file (cgg)",
	    "line 1\nli┃ne 2\nline 3\n",
	    {
	        "cggTOP", "TO┃P\nline 3\n"
	    }
	},
	{ "Change by repeat find (c;)",
	    "┃a-b-c-d\n",
	    {
	        "f-",  "a┃-b-c-d\n",
	        "l",   "a-┃b-c-d\n",
	        "c;X", "a-┃Xc-d\n",
	        "l",   "a-X┃c-d\n",
	        "c;Y", "a-X┃Yd\n"
	    }
	},
	{ "Yank forward till char (yt)",
	    "┃abc:def\n",
	    {
	        "yt:", "┃abc:def\n",
	        "$",   "abc:de┃f\n",
	        "p",   "abc:defab┃c\n"
	    }
	},
	{ "Open line on Markdown checkbox (- [ ] and - [x])",
	    "- [ ] ┃task1\n",
	    {
	        "otask2", "- [ ] task1\n- [ ] task┃2\n",
	        "o",      "- [ ] task1\n- [ ] task2\n┃\n"	// 空のまま抜けると自動挿入された "- [ ] " は消去される
	    }
	},
	{ "Open line on indented checked checkbox (  - [x])",
	    "  - [x] ┃done\n",
	    {
	        "onext", "  - [x] done\n  - [x] nex┃t\n"
	    }
	},
	{ "Join Japanese lines (J and 3J)",
	    "┃あいう\nえおか\nきくけ\n",
	    {
	        "J", "あいう┃ えおか\nきくけ\n"
	    }
	},
	{ "Join Japanese lines with spaces (3J)",
	    "┃日本語  \n  テスト\n末尾\n",
	    {
	        "3J", "日本語┃ テスト 末尾\n"
	    }
	},
};
QString removeCursor(const QString &src, int &pos, int &anchor) {
	QString dst;
	int p = 0;
	pos = 0;
	anchor = -1;
	for(auto ch: src) {
		if( ch == u'┃' ) {
			pos = p;
			if( anchor == pos ) anchor = -1;
		} else if( ch == u'《' ) {
			anchor = p;
		} else if( ch == u'》' ) {
			if( anchor < 0 )
				anchor = p - 1;
		} else {
			dst += ch;
			++p;
		}
	}
	return dst;
}
//	表示されているブロックのみからなる文書テキストを返す（折り畳まれた行はスキップする）
QString visiblePlainText(QTextDocument *doc) {
	QString text;
	bool first = true;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		if( !b.isVisible() ) continue;	//	折り畳まれた行はスキップ
		if( !first ) text += u'\n';
		first = false;
		text += b.text();
	}
	return text;
}
//	文書上の絶対位置を、表示テキスト上の位置に変換する。
//	折り畳まれたブロック内の位置は、その直前の表示テキスト末尾の位置に変換する。
int toVisiblePos(QTextDocument *doc, int pos) {
	int vpos = 0;
	bool first = true;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		if( b.isVisible() ) {
			if( !first ) vpos += 1;	//	区切りの '\n'
			first = false;
			if( pos <= b.position() + (int)b.text().size() )
				return vpos + qMax(0, pos - b.position());
			vpos += (int)b.text().size();
		} else if( pos >= b.position() && pos < b.position() + b.length() ) {
			return vpos;	//	折り畳まれたブロック内
		}
	}
	return vpos;
}
QString actualText(const QTextCursor& cursor) {
	QTextDocument *doc = cursor.document();
	QString act = visiblePlainText(doc);
	int vpos = qBound(0, toVisiblePos(doc, cursor.position()), (int)act.size());
	if( gvi.m_vMode == u'v' ) {
		int vanchor = qBound(0, toVisiblePos(doc, gvi.m_vAnchor), (int)act.size());
		int lo = qMin(vanchor, vpos);
		int hi = qMax(vanchor, vpos);
		int hiEnd = hi;
		if( hi < act.size() ) {
			hiEnd += (hi + 1 < act.size() && act[hi].isHighSurrogate() && act[hi + 1].isLowSurrogate()) ? 2 : 1;
		}
		act.insert(hiEnd, u'》');
		act.insert(vpos, u'┃');
		act.insert(lo, u'《');
	} else {
		act.insert(vpos, u'┃');
	}
	act.replace('\n', "\\n");
	return act;
}
//	期待値テキスト中の 『...』（折り畳まれて非表示のはずの行範囲）と
//	【...】（展開されて表示のはずの行範囲）のマーカーを取り除き、
//	非表示のはずの行番号（0 org.）の集合を返す（v0.3 #1417）。
//	actual テキストは折り畳まれた行を含まないので、『...』 の中身は stripped にも含めない。
//	『』【】はステップの期待値テキスト専用で、初期テキスト（m_initialText）では使わない。
QSet<int> parseFoldMarkers(const QString &src, QString &stripped) {
	QSet<int> hidden;
	stripped.clear();
	bool inFold = false;
	int line = 0;
	for(auto ch: src) {
		if( ch == u'『' ) {
			inFold = true;
		} else if( ch == u'』' ) {
			inFold = false;
		} else if( ch == u'【' || ch == u'】' ) {
			//	表示のはずの範囲のマーカー：取り除くだけ（非表示集合には影響しない）
		} else {
			if( inFold )
				hidden.insert(line);	//	折り畳まれた行は stripped に含めない
			else
				stripped += ch;
			if( ch == u'\n' ) ++line;
		}
	}
	return hidden;
}
//	実際の文書テキストを、非表示行を 『...』 で囲み、カーソル位置に ┃ を挿入した表記で返す（v0.3 #1417）
QString actualFoldText(const QTextCursor& cursor) {
	QTextDocument *doc = cursor.document();
	QStringList lines = doc->toPlainText().split(u'\n');
	int pos = cursor.position();
	int p = 0;
	for(int i = 0; i < lines.size(); ++i) {
		if( pos <= p + lines[i].size() ) {
			lines[i].insert(pos - p, u'┃');
			break;
		}
		p += lines[i].size() + 1;
	}
	QString act;
	bool inFold = false;
	int ln = 0;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next(), ++ln ) {
		if( !b.isVisible() && !inFold ) { act += u'『'; inFold = true; }
		if( b.isVisible() && inFold ) { act += u'』'; inFold = false; }
		if( ln < lines.size() ) act += lines[ln];
		if( b.next().isValid() ) act += u'\n';
	}
	if( inFold ) act += u'』';
	act.replace('\n', "\\n");
	return act;
}
void MainWindow::onAction_TestViCommands() {
	qDebug() << "MainWindow::onAction_TestViCommands()";
	addTab(QString("QA-%1").arg(++m_QA_tab_number));
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *editor = docWidget->m_editor;
	const ViStatus savedGvi = gvi;
	gvi = ViStatus();
	gvi.m_currentMode = ViMode::Normal;
	gvi.m_editor = editor;
	int total_tested = 0;
	int total_failed = 0;
	do_output("\n");
	do_output("Test vi commands...\n\n");
	int pos, anchor;
	for(int i = 0; i < viTestCases.size(); ++i) {
		gvi = ViStatus();
		gvi.m_currentMode = ViMode::Normal;
		gvi.m_vMode = u' ';
		gvi.m_editor = editor;
		do_output(viTestCases[i].m_name + ": ");
		editor->initUndoMgr();
		QTextCursor cursor = editor->textCursor();
		cursor.movePosition(QTextCursor::Start);
		cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
		cursor.insertText(removeCursor(viTestCases[i].m_initialText, pos, anchor));
		cursor.setPosition(pos);
		cursor.clearSelection();
		editor->setTextCursor(cursor);
		editor->savePrefferedX(cursor);
		QCoreApplication::processEvents();		//	溜まっているイベント処理
		const QStringList &steps = viTestCases[i].m_steps;
		if( (steps.size() % 2) != 0 ) {
			++total_tested;
			++total_failed;
			do_output(QString("\n[FAILED #%1] malformed test case (odd step count: %2)\n").arg(total_failed).arg(steps.size()));
			continue;
		}
		for(int k = 0; k + 1 < steps.size(); k+=2) {
			++total_tested;
			do_output(".");
			QString before = visiblePlainText(cursor.document());
			before.insert(toVisiblePos(cursor.document(), cursor.position()), u'┃');
			before.replace('\n', "\\n");
			const QString cmd_text = steps[k];
			for(int ci = 0; ci < cmd_text.size(); ++ci) {
				do_viCmd(cmd_text[ci], cursor);
				if( gvi.m_currentMode == ViMode::Insert ) {
					auto txt = gvi.m_insertedText = cmd_text.mid(ci+1);
					editor->openUndoBlock();
					editor->do_insertText(cursor, txt);
					exitInsertMode(cursor);
					break;
				} else if( gvi.m_currentMode == ViMode::CommandLine ) {
					if( cmd_text[ci] == u':' ) {
						do_exCmd(cmd_text.mid(ci+1), cursor);
						cursor = editor->textCursor();	// do_exCmd はエディタ側カーソルを移動させる
					    gvi.m_currentMode = ViMode::Normal;
					} else if( cmd_text[ci] == u'/' || cmd_text[ci] == u'?' ) {
						//	SPR #1204: 検索コマンドもテスト可能にする（本物の Enter 経路は do_vi_search を直接呼ぶ）
						do_vi_search(cmd_text.mid(ci), cursor, qMax(1, gvi.m_repeatCount), docWidget);
						cursor = editor->textCursor();	// do_vi_search はエディタ側カーソルを移動させる
						gvi.m_currentMode = ViMode::Normal;
						gvi.m_pendingCommand.clear();
						gvi.m_repeatCount = 0;
					}					
					break;
				}
			}
			editor->setTextCursor(cursor);
			QCoreApplication::processEvents();		//	溜まっているイベント処理
			cursor = editor->textCursor();
			QString expNoFold;
			QSet<int> expHidden = parseFoldMarkers(steps[k+1], expNoFold);
			QString exp = removeCursor(expNoFold, pos, anchor);
			//cursor = editor->textCursor();
			//int cpos2 = cursor.position();
			if( visiblePlainText(cursor.document()) != exp ) {
				QString exp = steps[k+1];
				exp.replace('\n', "\\n");
				QString act = actualText(cursor);
				++total_failed;
				do_output(QString("\n[FAILED #%1] wrong document text.\n").arg(total_failed));
				do_output(QString("Before:   '%1'\n").arg(before));
				do_output("Commands: '" + cmd_text + "'\n");
				do_output(QString("Expected: '%1'\nActual:   '%2'\n").arg(exp).arg(act));
				//do_output("expected:\n'" + exp + "', but:\n'" + cursor.document()->toPlainText() + "'\n");
				break;
			}
			if( toVisiblePos(cursor.document(), cursor.position()) != pos ) {
				//do_output(QString("wrong cursor position. pos = %1 expected, but %2\n").arg(pos).arg(cursor.position()));
				QString exp = steps[k+1];
				exp.replace('\n', "\\n");
				QString act = actualText(cursor);
				++total_failed;
				do_output(QString("\n[FAILED #%1] wrong cursor position.\n").arg(total_failed));
				do_output(QString("Before:   '%1'\n").arg(before));
				do_output("Commands: '" + cmd_text + "'\n");
				do_output(QString("Expected: '%1'\nActual:   '%2'\n").arg(exp).arg(act));
				//cursor.setPosition(pos);
				//editor->setTextCursor(cursor);
				break;
			}
			if( (anchor >= 0 && (gvi.m_vMode != u'v' || toVisiblePos(cursor.document(), gvi.m_vAnchor) != anchor))
				|| (anchor < 0 && gvi.m_vMode == u'v') ) {
				QString exp = steps[k+1];
				exp.replace('\n', "\\n");
				QString act = actualText(cursor);
				++total_failed;
				do_output(QString("\n[FAILED #%1] wrong visual selection.\n").arg(total_failed));
				do_output(QString("Before:   '%1'\n").arg(before));
				do_output("Commands: '" + cmd_text + "'\n");
				do_output(QString("Expected: '%1'\nActual:   '%2'\n").arg(exp).arg(act));
				break;
			}
			if( steps[k+1].contains(u'『') || steps[k+1].contains(u'【') ) {
				QSet<int> actHidden;
				int ln = 0;
				for( QTextBlock b = cursor.document()->begin(); b.isValid(); b = b.next(), ++ln )
					if( !b.isVisible() ) actHidden.insert(ln);
				if( actHidden != expHidden ) {
					QString exp = steps[k+1];
					exp.replace('\n', "\\n");
					QString act = actualFoldText(cursor);
					++total_failed;
					do_output(QString("\n[FAILED #%1] wrong fold state.\n").arg(total_failed));
					do_output(QString("Before:   '%1'\n").arg(before));
					do_output("Commands: '" + cmd_text + "'\n");
					do_output(QString("Expected: '%1'\nActual:   '%2'\n").arg(exp).arg(act));
					break;
				}
			}
		}
		do_output("\n");
	}
	gvi = savedGvi;
	const double successRate = total_tested > 0 ? (100.0 - total_failed * 100.0 / total_tested) : 0.0;
	QString mess = QString("\nTotal: %1 failed / %2 tested. (Success:%3%)")
					.arg(total_failed).arg(total_tested).arg(successRate, 0, 'f', 1);
	statusBar()->showMessage(mess);
	do_output(mess);
}
//----------------------------------------------------------------------
/*
{ "テスト名",
  左テキスト, 右テキスト,          ← 初期文書 兼 最初の期待値
  アクション, 左期待値, 右期待値,   ← 以後、この3つ組の繰り返し
  ...
}
テキストは行ごとの文字列の連結で、各行の先頭1文字がマーカー：

= 不変行、+ 追加行、! 変更行、- ダミー行（その側には存在しない行。実文書には入れない）
アクション文字列（runDiffAction / do_action）：
	先頭の L / R（省略時は L）で対象ペインを指定し、続けて以下を記述：
	  :exコマンド / /検索 / ?逆検索
	  v{viコマンド列}
	  @行:カラム[x|i文字列]  （移動のみ / 1文字削除 / 文字列挿入、\x1b で打ち切り）
	  d行 / J行 / b行 / w行:カラム / u / U
*/

QStringList g_diffTestCase[] = {
	{"Basic diff test",
		"=aaa\n",
		"=aaa\n",
	},
#if 1
	{"Delete left/right with modify",
		"=aaa\n"
		"!《bbb》\n"
		"=ccc\n"
		"+ddd\n",
		"=aaa\n"
		"!《xxx》\n"
		"=ccc\n"
		"-\n",
		"d4",
		"=aaa\n"
		"!《bbb》\n"
		"=ccc\n",
		"=aaa\n"
		"!《xxx》\n"
		"=ccc\n",
		"Rd2",
		"=aaa\n"
		"+bbb\n"
		"=ccc\n",
		"=aaa\n"
		"-\n"
		"=ccc\n",
	},
#endif
	{"Char delete and undo redo",
		"=aaa\n"
		"=bbb\n",
		"=aaa\n"
		"=bbb\n",
		"@1:2x",
		"!《aa》\n"
		"=bbb\n",
		"!《aaa》\n"
		"=bbb\n",
		"u",
		"=aaa\n"
		"=bbb\n",
		"=aaa\n"
		"=bbb\n",
		"U",
		"!《aa》\n"
		"=bbb\n",
		"!《aaa》\n"
		"=bbb\n",
		"R@2:1x",
		"!《aa》\n"
		"!《bbb》\n",
		"!《aaa》\n"
		"!《bb》\n",
	},
	{"Insert word on left",
		"=aaa bbb\n",
		"=aaa bbb\n",
		"L@1:5iXXX \x1b",
		"!aaa 《XXX 》bbb\n",
		"!aaa 《》bbb\n",
	},
	{"Insert word on right",
		"=aaa bbb\n",
		"=aaa bbb\n",
		"R@1:5iXXX \x1b",
		"!aaa 《》bbb\n",
		"!aaa 《XXX 》bbb\n",
	},
	{"Join lines",
		"!《aaa》\n"
		"=bbb\n",
		"!《aaabbb》\n"
		"=bbb\n",
		"J1",
		"!《aaa 》bbb\n"
		"-\n",
		"!《aaabbb》\n"
		"!bbb\n",
		"RJ1",
		"!《aaa》 bbb\n",
		"!《aaabbb》 bbb\n",
	},
	{"Unequal modify lines",
		"!《aaa》\n"
		"!《bbb》\n"
		"=ccc\n",
		"!《xxx》《》\n"
		"-\n"
		"=ccc\n",
	},
	{"Replace word before space",
		"!《aaa》 bbb\n",
		"!《xyz》 bbb\n",
		"@1:1x",
		"!《aa》 bbb\n",
		"!《xyz》 bbb\n",
	},
	//	追加 diff テストケース（Gemini先生レビューから Muse が選定、2026-11-17）
	{"Multiple diffs in one line",
		"=aaa bbb ccc\n",
		"=aaa bbb ccc\n",
		"L@1:5iXXX \x1b",
		"!aaa 《XXX 》bbb ccc\n",
		"!aaa 《》bbb ccc\n",
		"R@1:9iYYY \x1b",
		"!aaa 《XXX 》bbb 《》ccc\n",
		"!aaa 《》bbb 《YYY 》ccc\n",
	},
	{"Japanese word boundary",
		"!あいうえお《漢字》カタカナ\n",
		"!あいうえお《幹事》カタカナ\n",
	},
	{"Symbol word boundary",
		"!foo(《aaa》)\n",
		"!foo(《bbb》)\n",
	},
	{"Delete first line and undo",
		"=aaa\n"
		"=bbb\n",
		"=aaa\n"
		"=bbb\n",
		"d1",
		"-\n"
		"=bbb\n",
		"+aaa\n"
		"=bbb\n",
		"u",
		"=aaa\n"
		"=bbb\n",
		"=aaa\n"
		"=bbb\n",
	},
	{"Insert word at line head",
		"=aaa bbb\n",
		"=aaa bbb\n",
		"L@1:1iXXX \x1b",
		"!《XXX 》aaa bbb\n",
		"!《》aaa bbb\n",
	},
	{"Delete empty line",
		"=aaa\n"
		"=\n"
		"=bbb\n",
		"=aaa\n"
		"=\n"
		"=bbb\n",
		"d2",
		"=aaa\n"
		"-\n"
		"=bbb\n",
		"=aaa\n"
		"+\n"
		"=bbb\n",
	},
	{"Delete space between words",
		"=aa bbb\n",
		"=aa bbb\n",
		"L@1:3x",
		"!《aabbb》\n",
		"!《aa bbb》\n",
	},
	{"Char delete on right and undo redo",
		"=aaa\n"
		"=bbb\n",
		"=aaa\n"
		"=bbb\n",
		"R@1:2x",
		"!《aaa》\n"
		"=bbb\n",
		"!《aa》\n"
		"=bbb\n",
		"Ru",
		"=aaa\n"
		"=bbb\n",
		"=aaa\n"
		"=bbb\n",
		"RU",
		"!《aaa》\n"
		"=bbb\n",
		"!《aa》\n"
		"=bbb\n",
	},
	{"Unequal modify lines (reversed)",
		"!aaa《 》bbb\n"
		"-\n",
		"!aaa《》\n"
		"!bbb\n",
	},
	//	Clause 提案テストケース
	// 1. 行単位（#0583, 0593, 0659, 0720, 1122）
	{"Extra line in middle",
		"=aaa\n+bbb\n=ccc\n",
		"=aaa\n-\n=ccc\n",
	},
	{"Extra lines at head and tail",
		"+aaa\n=bbb\n+ccc\n",
		"-\n=bbb\n-\n",
	},
	{"Blank line vs missing line",
		"=aaa\n+\n=bbb\n",
		"=aaa\n-\n=bbb\n",
	},
	// 3. 記号トークンの差（#1361）
	{"Symbol run differs",
		"!a《(》b\n",
		"!a《((》b\n",
	},
	// 6. 不均等ブロックの拡張（2→1 の類推。実装の出力と要照合）
	{"Unequal modify lines (3 to 1)",
		"!《aaa》\n!《bbb》\n!《ccc》\n",
		"!《xxx》《》\n-\n-\n",
	},
	{"Insert on right vs longer left (#1426, #1428)",
		"+aaa\n+bbb\n+ccc\n",
		"-\n-\n-\n",
		"R@4:1ia",
		"!《aaa》\n!《bbb》\n!《ccc》\n",
		"!《a》┃《》\n-\n-\n",
		"R@1:2ia",
		"!《aaa》\n!《bbb》\n!《ccc》\n",
		"!《aa》┃《》\n-\n-\n",
	},
	{"Insert at line end keeps peer cursor on same line (#1429)",
		"=abc\n=def\n=ghi\n",
		"=abc\n=def\n=ghi\n",
		"R@2:4ix",
		"=abc\n!《def》┃\n=ghi\n",
		"=abc\n!《defx》┃\n=ghi\n",
	},
	{"Split line with newline and undo",
		"=aaa\n+bbb\n=ccc\n",
		"=aaa\n-\n=ccc\n",
		"R@3:2i\n",
		"=aaa\n!《bbb》\n!《ccc》\n",
		"=aaa\n!《c》\n!┃《cc》\n",
		"Ru",
		"=aaa\n+bbb\n=ccc\n",
		"=aaa\n-\n=ccc\n",
		"RU",
		"=aaa\n!《bbb》\n!《ccc》\n",
		"=aaa\n!《c》\n!《cc》\n",
	},
	{"Insert word at line end",
		"=aaa\n",
		"=aaa\n",
		"R@1:4i XXX\x1b",
		"!aaa┃《》\n",
		"!aaa《 XXX》┃\n",
	},
	{"Insert on left vs longer right (#1426, #1428 reversed)",
		"-\n-\n-\n",
		"+aaa\n+bbb\n+ccc\n",
		"L@4:1ia",
		"!《a》┃《》\n-\n-\n",
		"!《aaa》\n!《bbb》\n!《ccc》\n",
		"L@1:2ia",
		"!《aa》┃《》\n-\n-\n",
		"!《aaa》\n!《bbb》\n!《ccc》\n",
	},
	{"Multi-step edit with dummy lines and undo",
		"=aaa\n=bbb\n=ccc\n",
		"=aaa\n=bbb\n=ccc\n",
		"Ld2",
		"=aaa\n-\n=ccc\n",
		"=aaa\n+bbb\n=ccc\n",
		"L@3:1iX\x1b",
		"=aaa\n!《Xccc》《》\n-\n",
		"=aaa\n!《bbb》\n!《ccc》\n",
		"Lu",
		"=aaa\n-\n=ccc\n",
		"=aaa\n+bbb\n=ccc\n",
		"Lu",
		"=aaa\n=bbb\n=ccc\n",
		"=aaa\n=bbb\n=ccc\n",
	},
	{"Surrogate pair edit and cursor",
		"=a\xF0\x9F\x98\x80" "b\n",
		"=a\xF0\x9F\x98\x80" "b\n",
		"L@1:3iX\x1b",
		"!a\xF0\x9F\x98\x80《X┃b》\n",
		"!a\xF0\x9F\x98\x80《b》\n",
	},
	{"Uneven modify hunk cursor sync and block reflect (#1446)",
		"!《AAA》\n!《BBB》\n=CCC\n!《EEE》\n=GGG\n",
		"!《XXX》《》\n-\n=CCC\n!《FFF》\n=GGG\n",
		"L@3:1",
		"!《AAA》\n!《BBB》\n=┃CCC\n!《EEE》\n=GGG\n",
		"!《XXX》《》\n-\n=┃CCC\n!《FFF》\n=GGG\n",
		"Lb4",
		"!《AAA》\n!《BBB》\n=CCC\n=EEE\n=GGG\n",
		"!《XXX》《》\n-\n=CCC\n=EEE\n=GGG\n",
	},
	{"Apply diff block on uneven modify hunk with padding (#1447)",
		"!《AAA》\n!《BBB》\n",
		"!《XXX》《》\n-\n",
		"Lb1",
		"=AAA\n=BBB\n",
		"=AAA\n=BBB\n",
		"Ru",
		"!《AAA》\n!《BBB》\n",
		"!《XXX》《》\n-\n",
	},
	{"Reflect word from extra modified line opposite padding (#1447)",
		"!《AAA》\n!《BBB》\n",
		"!《XXX》《》\n-\n",
		"Lw2:1",
		"+AAA\n=BBB\n",
		"-\n=BBB\n",
	},
	{"Apply diff block add and delete at tail (#1447)",
		"=AAA\n+BBB\n",
		"=AAA\n-\n",
		"Lb2",
		"=AAA\n=BBB\n",
		"=AAA\n=BBB\n",
		"Ru",
		"=AAA\n+BBB\n",
		"=AAA\n-\n",
		"Rb2",
		"=AAA\n",
		"=AAA\n",
	},
	{"Ex substitute in diff mode skips dummy lines and supports undo (#1451)",
		"-\n=keep\n=aaa\n",
		"+xxx\n=keep\n=aaa\n",
		"L:1,1s/^/X/",
		"-\n=keep\n=aaa\n",
		"+xxx\n=keep\n=aaa\n",
		"L:3,3s/^/X/",
		"-\n=keep\n!《Xaaa》\n",
		"+xxx\n=keep\n!《aaa》\n",
		"Lu",
		"-\n=keep\n=aaa\n",
		"+xxx\n=keep\n=aaa\n",
	},
	{"Diff right pane ex, search, and word motions target diffview (#1452)",
		"=one two three\n=alpha beta\n=last line\n",
		"=one two three\n=alpha beta\n=last line\n",
		"Rvw",
		"=one ┃two three\n=alpha beta\n=last line\n",
		"=one ┃two three\n=alpha beta\n=last line\n",
		"Rve",
		"=one tw┃o three\n=alpha beta\n=last line\n",
		"=one tw┃o three\n=alpha beta\n=last line\n",
		"Rvb",
		"=one ┃two three\n=alpha beta\n=last line\n",
		"=one ┃two three\n=alpha beta\n=last line\n",
		"R/beta",
		"=one two three\n=alpha ┃beta\n=last line\n",
		"=one two three\n=alpha ┃beta\n=last line\n",
		"R?one",
		"=┃one two three\n=alpha beta\n=last line\n",
		"=┃one two three\n=alpha beta\n=last line\n",
		"R:3",
		"=one two three\n=alpha beta\n=┃last line\n",
		"=one two three\n=alpha beta\n=┃last line\n",
		"R:s/last/final/",
		"=one two three\n=alpha beta\n!┃《last》 line\n",
		"=one two three\n=alpha beta\n!┃《final》 line\n",
		"R:d",
		"=one two three\n=alpha beta\n+last line\n",
		"=one two three\n=┃alpha beta\n-\n",
	},
	//	優先度高テスト拡充（Gemini 提案）：Rw および日本語・絵文字の単語反映
	{"Reflect word right-to-left (Rw) and left undo",
		"!aaa 《bbb》 ccc\n",
		"!aaa 《xxx》 ccc\n",
		"Rw1:5",
		"=aaa xxx ccc\n",
		"=aaa xxx ccc\n",
		"Lu",
		"!aaa 《bbb》 ccc\n",
		"!aaa 《xxx》 ccc\n",
	},
	{"Reflect Japanese word (Rw and Lw)",
		"!あいうえお《漢字》カタカナ\n",
		"!あいうえお《幹事》カタカナ\n",
		"Rw1:6",
		"=あいうえお幹事カタカナ\n",
		"=あいうえお幹事カタカナ\n",
		"Lu",
		"!あいうえお《漢字》カタカナ\n",
		"!あいうえお《幹事》カタカナ\n",
		"Lw1:6",
		"=あいうえお漢字カタカナ\n",
		"=あいうえお漢字カタカナ\n",
	},
	{"Reflect word after surrogate pair emoji (Rw and Lw)",
		"!a\xF0\x9F\x98\x80《foo》 b\n",
		"!a\xF0\x9F\x98\x80《bar》 b\n",
		"Rw1:3",
		"=a\xF0\x9F\x98\x80" "bar b\n",
		"=a\xF0\x9F\x98\x80" "bar b\n",
		"Lu",
		"!a\xF0\x9F\x98\x80《foo》 b\n",
		"!a\xF0\x9F\x98\x80《bar》 b\n",
		"Lw1:3",
		"=a\xF0\x9F\x98\x80" "foo b\n",
		"=a\xF0\x9F\x98\x80" "foo b\n",
	},
};
void set_text(MarkdownEditor* editor, const QString& text) {
	editor->removeAllDummyLines();	//	前のケースのダミー行と diff 状態（ブロック番号表・挿入フラグ）を持ち越さない
	editor->clear();
	editor->initUndoMgr();
	QTextCursor cursor = editor->textCursor();
	//auto lst = text.split(u'\n', Qt::SkipEmptyParts);
	auto lst = text.split(QRegularExpression("(?<=\n)"), Qt::SkipEmptyParts);
	//if( text.back() == "\n" )
	//	lst.pop_back();		//	余分な改行のみ最終行削除
	int curPos = 0;
	bool hasCursor = false;
	for(const auto &t : lst) {
		if( !t.startsWith('-') ) {	//	削除行でなければ、
			QString t2 = t.mid(1);
			t2.remove(u'《');	//	範囲指定の括弧は文書には入れない
			t2.remove(u'》');
			int cix = t2.indexOf(u'┃');
			if( cix >= 0 ) {
				curPos = cursor.position() + cix;
				hasCursor = true;
				t2.remove(u'┃');
			}
			cursor.insertText(t2);
		}
	}
	cursor.setPosition(hasCursor ? curPos : 0);
	editor->setTextCursor(cursor);
}
//	コードポイント単位の文字数を返す
static int codePointCount(const QString& s) {
	int n = 0;
	for(int i = 0; i < s.size(); ) {
		i += (i + 1 < s.size() && s[i].isHighSurrogate() && s[i + 1].isLowSurrogate()) ? 2 : 1;
		++n;
	}
	return n;
}
//	0始まりのコードポイント番号 nth に対応する UTF-16 インデックスを返す（nth == 文字数 の場合は s.size()）
static int indexOfCodePoint(const QString& s, int nth) {
	int idx = 0;
	for(int k = 0; k < nth && idx < s.size(); ++k)
		idx += (idx + 1 < s.size() && s[idx].isHighSurrogate() && s[idx + 1].isLowSurrogate()) ? 2 : 1;
	return idx;
}
//	アクション文字列の pos から始まる10進数を読み取る。読めなければ false
static bool parseNumber(const QString& text, int& pos, int& value) {
	int start = pos;
	while( pos < text.size() && text[pos].isDigit() )
		++pos;
	if( pos == start ) return false;
	bool ok = false;
	value = text.mid(start, pos - start).toInt(&ok);
	return ok;
}
//	diff テストのアクションを実行する。不正な書式の場合は false を返し、error に理由を格納する
//	書式：[L|R]（省略時は L）の後に、@行:カラム[x|i文字列] / b行 / w行:カラム / d行 / J行 / u / U のいずれか
bool do_action(MarkdownEditor* editor, MarkdownEditor* diffview, const QString& text, QString& error) {
	if( text.isEmpty() ) return true;
	MarkdownEditor *ptr = editor;
	int i = 0;
	if( text[0] == u'L' ) {
		++i;
	} else if( text[0] == u'R' ) {
		ptr = diffview;


		++i;





	}
	if( i >= text.size() ) {
		error = QStringLiteral("no command");
		return false;
	}
	QTextDocument *doc = ptr->document();
	if( text[i] == u'@' ) {	//	@行:カラム（カーソル移動のみ、または x / i）
		++i;
		int line = 0, col = 0;
		if( !parseNumber(text, i, line) || i >= text.size() || text[i] != u':' ) {
			error = QStringLiteral("bad @line:col");
			return false;
		}
		++i;
		if( !parseNumber(text, i, col) ) {
			error = QStringLiteral("bad @line:col");
			return false;
		}
		QChar cmd = (i < text.size()) ? text[i] : QChar();
		if( !cmd.isNull() && cmd != u'x' && cmd != u'i' ) {
			error = QStringLiteral("@ must be followed by x or i");
			return false;
		}
		if( !cmd.isNull() ) ++i;
		if( line < 1 || line > doc->blockCount() ) {
			error = QStringLiteral("line out of range");
			return false;
		}
		QTextBlock block = doc->findBlockByNumber(line - 1);
		if( isDummyLine(ptr, block) ) {
			error = QStringLiteral("dummy line");
			return false;
		}
		QString blockText = block.text();
		int nChars = codePointCount(blockText);
		if( col < 1 || col > nChars + 1 ) {
			error = QStringLiteral("column out of range");
			return false;
		}
		QTextCursor cursor(doc);
		cursor.setPosition(block.position() + indexOfCodePoint(blockText, col - 1));
		if( cmd.isNull() ) {
			ptr->setTextCursor(cursor);
			return true;
		}
		if( cmd == u'x' ) {
			if( i != text.size() ) {
				error = QStringLiteral("trailing characters after x");
				return false;
			}
			if( col == nChars + 1 ) {
				error = QStringLiteral("no character at line end");
				return false;
			}
			ptr->do_deleteText(cursor);
		} else {	//	cmd == u'i'：残りの文字列を挿入（0x1b があればそこで打ち切り）
			QString t = text.mid(i);

			int ix = t.indexOf(QChar(0x1b));	//	Esc
			if( ix >= 0 )
				t = t.left(ix);



			ptr->do_insertText(cursor, t);

		}
		ptr->setTextCursor(cursor);
		return true;
	}
	if( text[i] == u'd' || text[i] == u'J' ) {	//	d行：行削除、J行：次の行と連結
		QChar cmd = text[i];
		++i;
		int line = 0;
		if( !parseNumber(text, i, line) || i != text.size() ) {
			error = QStringLiteral("bad line number");
			return false;
		}
		if( line < 1 || line > doc->blockCount() ) {
			error = QStringLiteral("line out of range");
			return false;
		}
		QTextBlock block = doc->findBlockByNumber(line - 1);
		if( isDummyLine(ptr, block) ) {
			error = QStringLiteral("dummy line");
			return false;
		}
		QTextCursor cursor(doc);
		if( cmd == u'd' ) {
			int start = block.position();
			int end;
			if( block.next().isValid() )
				end = start + block.length();	//	改行ごと削除
			else if( block.previous().isValid() ) {
				start -= 1;	//	直前の改行ごと削除
				end = block.position() + block.length() - 1;
			} else
				end = start + block.length() - 1;	//	唯一の行：本文のみ削除
			cursor.setPosition(start);
			cursor.setPosition(end, QTextCursor::KeepAnchor);
			ptr->do_deleteText(cursor);
		} else {	//	cmd == u'J'
			QTextBlock next = block.next();
			if( !next.isValid() ) {
				error = QStringLiteral("no next line to join");
				return false;
			}
			if( isDummyLine(ptr, next) ) {
				error = QStringLiteral("next line is a dummy line");
				return false;
			}
			//	vi の J と同様に、現在行の行末空白と次行の行頭空白を取り除き、原則として空白を1つ挟んで連結する（v0.3 #1400）
			QString curText = block.text();
			QString nextText = next.text();
			int trailing = 0;
			while( trailing < curText.size() && (curText[curText.size() - 1 - trailing] == u' ' || curText[curText.size() - 1 - trailing] == u'\t') )
				++trailing;
			int leading = 0;
			while( leading < nextText.size() && (nextText[leading] == u' ' || nextText[leading] == u'\t') )
				++leading;
			bool needsSpace = curText.size() != trailing && nextText.size() != leading && nextText[leading] != u')';
			ptr->openUndoBlock();
			cursor.setPosition(block.position() + (int)curText.size() - trailing);
			cursor.setPosition(next.position() + leading, QTextCursor::KeepAnchor);
			ptr->do_deleteText(cursor);
			if( needsSpace )
				ptr->do_insertText(cursor, QStringLiteral(" "));
			ptr->closeUndoBlock();
		}
		ptr->setTextCursor(cursor);
		return true;
	}
	if( text[i] == u'b' ) {	//	b行：差分ブロック反映（applyDiffBlock）
		++i;
		int line = 0;
		if( !parseNumber(text, i, line) || i != text.size() ) {
			error = QStringLiteral("bad line number");
			return false;
		}
		if( line < 1 || line > doc->blockCount() ) {
			error = QStringLiteral("line out of range");
			return false;
		}
		QTextBlock block = doc->findBlockByNumber(line - 1);
		ptr->applyDiffBlock(block);
		return true;
	}
	if( text[i] == u'w' ) {	//	w行:カラム：単語差分反映（reflectWordToPeer）
		++i;
		int line = 0, col = 0;
		if( !parseNumber(text, i, line) || i >= text.size() || text[i] != u':' ) {
			error = QStringLiteral("bad w line:col");
			return false;
		}
		++i;
		if( !parseNumber(text, i, col) || i != text.size() ) {
			error = QStringLiteral("bad w line:col");
			return false;
		}
		if( line < 1 || line > doc->blockCount() ) {
			error = QStringLiteral("line out of range");
			return false;
		}
		QTextBlock block = doc->findBlockByNumber(line - 1);
		if( isDummyLine(ptr, block) ) {
			error = QStringLiteral("dummy line");
			return false;
		}
		QString blockText = block.text();
		int posInBlock = indexOfCodePoint(blockText, col - 1);
		auto *userData = dynamic_cast<DiffBlockUserData*>(block.userData());
		if( !userData ) {
			error = QStringLiteral("no word diff data on block");
			return false;
		}
		for(const auto &range : userData->ranges) {
			if( posInBlock >= range.start && posInBlock < range.start + range.length ) {
				ptr->reflectWordToPeer(block, range.start, range.length, blockText.mid(range.start, range.length));
				return true;
			}
		}
		error = QStringLiteral("no word diff range at column");
		return false;
	}
	if( text[i] == u'u' || text[i] == u'U' ) {
		if( i + 1 != text.size() ) {
			error = QStringLiteral("trailing characters");
			return false;
		}
		if( text[i] == u'u' )
			ptr->do_undo();
		else
			ptr->do_redo();
		return true;
	}
	error = QStringLiteral("unknown action format");
	return false;
}
//	期待値テキストを行ごとのリストに分割する
static QStringList splitDiffRows(const QString& text) {
	return text.split(QRegularExpression("(?<=\\n)"), Qt::SkipEmptyParts);
}
//	期待値の1行から、マーカーと末尾の改行を除いた本文を取り出す
static QString diffRowBody(const QString& row) {
	QString body = row.mid(1);
	if( body.endsWith(u'\n') ) body.chop(1);
	return body;
}
struct DiffExpect {
	QString plain;					//	《》と┃を取り除いた本文
	QList<QPair<int, int>> ranges;	//	強調範囲（開始・長さ、いずれもコードポイント単位）
	QList<int> gaps;				//	欠落位置（コードポイント単位）
	int cursorCol = -1;				//	┃の UTF-16 オフセット（指定なしは -1）
};
//	期待値の行本文を解析し、強調範囲・欠落位置・カーソル位置を取り出す。《》や┃が不正な場合は false
static bool parseDiffExpect(const QString& rawBody, DiffExpect& out) {
	out.cursorCol = -1;
	QString body;
	body.reserve(rawBody.size());
	int plainIdx = 0;
	for(int i = 0; i < rawBody.size(); ++i) {
		QChar c = rawBody[i];
		if( c == u'┃' ) {
			if( out.cursorCol >= 0 ) return false;	//	同一行に複数の┃は不可
			out.cursorCol = plainIdx;
		} else {
			body += c;
			if( c != u'《' && c != u'》' ) ++plainIdx;
		}
	}
	out.plain = body;
	out.plain.remove(u'《');
	out.plain.remove(u'》');
	out.ranges.clear();
	out.gaps.clear();
	int cp = 0;		//	コードポイント単位の現在位置
	int i = 0;
	while( i < body.size() ) {
		if( body[i] == u'《' ) {
			int j = i + 1;
			while( j < body.size() && body[j] != u'》' ) {
				if( body[j] == u'《' ) return false;	//	ネストは不可
				++j;
			}
			if( j >= body.size() ) return false;		//	閉じられていない
			int innerCp = codePointCount(body.mid(i + 1, j - i - 1));
			if( innerCp == 0 )
				out.gaps.append(cp);
			else
				out.ranges.append({cp, innerCp});
			cp += innerCp;
			i = j + 1;
		} else if( body[i] == u'》' ) {
			return false;	//	対応する 《 が無い
		} else {
			i += (i + 1 < body.size() && body[i].isHighSurrogate() && body[i + 1].isLowSurrogate()) ? 2 : 1;
			++cp;
		}
	}
	return true;
}
//	《...》で囲まれた部分（中身ごと）と《》を取り除いた残りを返す
static QString stripDiffRanges(const QString& body) {
	QString out;
	bool in = false;
	for(int i = 0; i < body.size(); ++i) {
		if( body[i] == u'《' )
			in = true;
		else if( body[i] == u'》' )
			in = false;
		else if( !in && body[i] != u'┃' )
			out += body[i];
	}
	return out;
}
//	期待値ペアの自己整合性チェック（lint）。不正な場合は false を返し、error に理由を格納する
static bool lint_diff_pair(const QString& leftText, const QString& rightText, QString& error) {
	if( leftText.count(u'┃') > 1 || rightText.count(u'┃') > 1 ) {
		error = QStringLiteral("multiple ┃ cursor markers");
		return false;
	}
	auto lrows = splitDiffRows(leftText);
	auto rrows = splitDiffRows(rightText);
	if( lrows.size() != rrows.size() ) {
		error = QStringLiteral("left/right line counts differ");
		return false;
	}
	auto isMarker = [](QChar c) { return c == u'=' || c == u'+' || c == u'!' || c == u'-'; };
	for(int r = 0; r < lrows.size(); ++r) {
		QChar lm = lrows[r][0], rm = rrows[r][0];
		if( !isMarker(lm) || !isMarker(rm) ) {
			error = QString("bad line marker at row %1").arg(r + 1);
			return false;
		}
		bool pairOK = (lm == u'+' && rm == u'-') || (lm == u'-' && rm == u'+')
			|| (lm == u'!' && rm == u'!') || (lm == u'=' && rm == u'=')
			|| (lm == u'!' && rm == u'-') || (lm == u'-' && rm == u'!');
		if( !pairOK ) {
			error = QString("marker mismatch at row %1").arg(r + 1);
			return false;
		}
		QString lbody = diffRowBody(lrows[r]);
		QString rbody = diffRowBody(rrows[r]);
		if( (lm == u'-' && !lbody.isEmpty()) || (rm == u'-' && !rbody.isEmpty()) ) {
			error = QString("dummy line has text at row %1").arg(r + 1);
			return false;
		}
		if( lm == u'=' ) {
			if( lbody.contains(u'《') || lbody.contains(u'》') || rbody.contains(u'《') || rbody.contains(u'》') ) {
				error = QString("《》 on = line at row %1").arg(r + 1);
				return false;
			}
			QString lp = lbody, rp = rbody;
			lp.remove(u'┃');
			rp.remove(u'┃');
			if( lp != rp ) {
				error = QString("= lines differ at row %1").arg(r + 1);
				return false;
			}
		}
		if( (lm == u'+' && (lbody.contains(u'《') || lbody.contains(u'》')))
			|| (rm == u'+' && (rbody.contains(u'《') || rbody.contains(u'》'))) ) {
			error = QString("《》 on + line at row %1").arg(r + 1);
			return false;
		}
		if( lm == u'!' || rm == u'!' ) {
			DiffExpect le, re;
			if( !parseDiffExpect(lbody, le) || !parseDiffExpect(rbody, re) ) {
				error = QString("bad 《》 pairing at row %1").arg(r + 1);
				return false;
			}
			if( lm == u'!' && rm == u'!' ) {
				if( le.plain == re.plain ) {
					error = QString("! lines have identical text at row %1").arg(r + 1);
					return false;
				}
				if( le.ranges.isEmpty() && le.gaps.isEmpty() && re.ranges.isEmpty() && re.gaps.isEmpty() ) {
					error = QString("! line without ranges or gaps at row %1").arg(r + 1);
					return false;
				}




			}
		}
	}
	//	共通部分のチェックは、連続する ! 行（変更ハンク）をまとめて行う。
	//	単語単位比較はハンク全体を連結して比較する仕様のため、共通部分が行をまたぐことがある。
	auto isHunkRow = [](QChar lm, QChar rm) {
		return (lm == u'!' && rm == u'!') || (lm == u'!' && rm == u'-') || (lm == u'-' && rm == u'!');
	};
	for(int r = 0; r < lrows.size();) {
		if( !isHunkRow(lrows[r][0], rrows[r][0]) ) { ++r; continue; }
		int start = r;
		QString lCommon, rCommon;
		while( r < lrows.size() && isHunkRow(lrows[r][0], rrows[r][0]) ) {
			lCommon += stripDiffRanges(diffRowBody(lrows[r]));
			rCommon += stripDiffRanges(diffRowBody(rrows[r]));
			++r;
		}
		if( lCommon != rCommon ) {
			error = QString("common parts of ! lines differ at row %1").arg(start + 1);
			return false;
		}
	}
	return true;
}
//	実測の diff 状態を、期待値と同じ記法のテキストに変換する（失敗時のダンプ用）
static QString dump_diff_side(MarkdownEditor* editor) {
	QList<QTextBlock> blocks;
	for(QTextBlock b = editor->document()->begin(); b.isValid(); b = b.next())
		blocks.append(b);
	if( blocks.size() > 1 && blocks.last().text().isEmpty() )
		blocks.removeLast();	//	末尾改行に対応する余分な最終ブロックは除く
	QString out;
	for(const auto& block: blocks) {
		if( isDummyLine(editor, block) ) {
			out += "-\n";
			continue;
		}
		QString text = block.text();
		int diff = getDiff(editor, block);
		QChar marker = diff == 0 ? u'=' : diff == MODIFIED_LINE ? u'!' : u'+';
		if( marker != u'!' ) {
			out += marker + text + "\n";
			continue;
		}
		//	変更行：範囲と欠落位置を《》で表す（実測側は行の長さで切り取る）
		QList<QPair<int, int>> ranges;
		QList<int> gaps;
		if( auto *ud = dynamic_cast<DiffBlockUserData*>(block.userData()) ) {
			int textLen = (int)text.size();
			for(const auto& r: ud->ranges) {
				int start = qMin(r.start, textLen);
				int end = qMin(r.start + r.length, textLen);
				ranges.append({start, end - start});
			}
			for(int g: ud->gaps)
				gaps.append(qMin(g, textLen));
		}
		QString annotated;
		int ri = 0, gi = 0, openEnd = -1;
		for(int pos = 0; pos <= text.size(); ++pos) {
			if( openEnd == pos ) {
				annotated += u'》';
				openEnd = -1;
			}
			while( gi < gaps.size() && gaps[gi] == pos ) {
				annotated += "《》";
				++gi;
			}
			if( ri < ranges.size() && ranges[ri].first == pos ) {
				annotated += u'《';
				openEnd = pos + ranges[ri].second;
				++ri;
			}
			if( pos < text.size() )
				annotated += text[pos];
		}
		if( openEnd >= 0 )
			annotated += u'》';
		out += marker + annotated + "\n";
	}
	return out;
}
bool MainWindow::test_diff_line(MarkdownEditor* editor, const QString& text, int& total_failed) {
	QTextBlock block = editor->document()->begin();
	auto lst = splitDiffRows(text);
	int expectedCursorBlock = -1, expectedCursorCol = -1;
	for(const auto &t : lst) {
		if( !block.isValid() ) {
			do_output(QString("\n[FAILED #%1] Unexpected end of document (fewer blocks than expected)\n").arg(++total_failed));
			return false;
		}
		QChar marker = t[0];
		DiffExpect exp;
		parseDiffExpect(diffRowBody(t), exp);	//	《》の対応の正しさは lint で検証済み
		if( exp.cursorCol >= 0 ) {
			expectedCursorBlock = block.blockNumber();
			expectedCursorCol = exp.cursorCol;
		}
		if( marker == u'-' ) {
			if( !isDummyLine(editor, block) ) {
				do_output(QString("\n[FAILED #%1] Expected block %2 to be a dummy line\n").arg(++total_failed).arg(block.blockNumber()));
				return false;
			}
		} else {
			if( isDummyLine(editor, block) ) {
				do_output(QString("\n[FAILED #%1] Expected block %2 NOT to be a dummy line\n").arg(++total_failed).arg(block.blockNumber()));
				return false;
			}
			if( block.text() != exp.plain ) {
				do_output(QString("\n[FAILED #%1] Block %2 text mismatch: expected '%3', got '%4'\n").arg(++total_failed).arg(block.blockNumber()).arg(exp.plain).arg(block.text()));
				return false;
			}
			int expectedDiff = marker == u'=' ? 0 : marker == u'+' ? ADDED_LINE : MODIFIED_LINE;
			int actualDiff = getDiff(editor, block);
			if( actualDiff != expectedDiff ) {
				do_output(QString("\n[FAILED #%1] Block %2 diff state mismatch: expected %3, got %4\n").arg(++total_failed).arg(block.blockNumber()).arg(expectedDiff).arg(actualDiff));
				return false;
			}
			if( marker == u'!' ) {
				QList<QPair<int, int>> expRanges;
				for(const auto& r: exp.ranges) {
					int start = indexOfCodePoint(exp.plain, r.first);
					expRanges.append({start, indexOfCodePoint(exp.plain, r.first + r.second) - start});
				}
				QList<int> expGaps;
				for(int g: exp.gaps)
					expGaps.append(indexOfCodePoint(exp.plain, g));
				QList<QPair<int, int>> actRanges;
				QList<int> actGaps;
				if( auto *ud = dynamic_cast<DiffBlockUserData*>(block.userData()) ) {
					int textLen = (int)block.text().size();
					for(const auto& r: ud->ranges) {
						int start = qMin(r.start, textLen);
						int end = qMin(r.start + r.length, textLen);
						actRanges.append({start, end - start});
					}
					for(int g: ud->gaps)
						actGaps.append(qMin(g, textLen));
				}
				// 隣接する範囲は表示上等価なので、比較前に結合して同一視する
				auto mergeAdjacent = [](QList<QPair<int, int>> ranges) {
					QList<QPair<int, int>> merged;
					for(const auto& r: ranges) {
						if( !merged.isEmpty() && merged.last().first + merged.last().second == r.first )
							merged.last().second += r.second;
						else
							merged.append(r);
					}
					return merged;
				};
				auto actMerged = mergeAdjacent(actRanges);
				// 結合後も残る長さ０の範囲（行末の改行トークンの差分等）は、表示上ギャップと区別がつかないためギャップとして比較する
				QList<QPair<int, int>> actRangesCmp;
				for(const auto& r: actMerged) {
					if( r.second == 0 ) {
						if( !actGaps.contains(r.first) ) actGaps.append(r.first);
					} else
						actRangesCmp.append(r);
				}
				std::sort(actGaps.begin(), actGaps.end());
				if( actRangesCmp != mergeAdjacent(expRanges) || actGaps != expGaps ) {
					do_output(QString("\n[FAILED #%1] Block %2 word ranges/gaps mismatch\n").arg(++total_failed).arg(block.blockNumber()));
					return false;
				}
			}
		}




		block = block.next();
	}
	if( block.isValid() ) {
		const bool isTrailingEmptyOnly = !block.next().isValid() && block.text().isEmpty();
		if( !isTrailingEmptyOnly ) {
			do_output(QString("\n[FAILED #%1] Extra unexpected block %2 ('%3')\n").arg(++total_failed).arg(block.blockNumber()).arg(block.text()));
			return false;
		}
	}
	if( expectedCursorBlock >= 0 ) {
		QTextCursor cur = editor->textCursor();
		int actBlock = cur.blockNumber();
		int actCol = cur.position() - cur.block().position();
		if( actBlock != expectedCursorBlock || actCol != expectedCursorCol ) {
			do_output(QString("\n[FAILED #%1] Cursor position mismatch: expected (block %2, col %3), got (block %4, col %5)\n")
				.arg(++total_failed).arg(expectedCursorBlock).arg(expectedCursorCol).arg(actBlock).arg(actCol));
			return false;
		}
	}
	return true;
}
void MainWindow::onAction_TestDiff() {
	qDebug() << "onAction_TestDiff()";
	addTab(QString("QA-%1").arg(++m_QA_tab_number));
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->setupDiffMode();
	docWidget->updatePanes();
	do_output("\nTest diff...\n");
	int total_tested = 0;
	int total_failed = 0;
	MarkdownEditor *editor = docWidget->m_editor;
	MarkdownEditor *diffview = docWidget->m_diffview;
	const QString savedPrefix = m_prefixLabel ? m_prefixLabel->text() : QString();
	const QString savedCmdText = m_cmdLine ? m_cmdLine->text() : QString();
	const ViStatus savedGvi = gvi;
	gvi = ViStatus();
	gvi.m_currentMode = ViMode::Normal;
	gvi.m_vMode = u' ';
	gvi.m_editor = editor;
	auto runDiffAction = [&](const QString &act, QString &error) -> bool {
		if( !act.isEmpty() ) {
			MarkdownEditor *ptr = editor;
			int idx = 0;
			if( act[0] == u'L' ) ++idx;
			else if( act[0] == u'R' ) { ptr = diffview; ++idx; }
			if( idx < act.size() ) {
				QChar ch = act[idx];
				if( ch == u':' || ch == u'/' || ch == u'?' ) {
					gvi.m_prevFocusWidget = ptr;
					gvi.m_editor = ptr;
					m_prefixLabel->setText(QString(ch));
					m_cmdLine->setText(act.mid(idx + 1));
					on_cmdLine_enter();
					return true;
				}
				if( ch == u'v' && idx + 1 < act.size() ) {
					ptr->setFocus();
					gvi.m_editor = ptr;
					QTextCursor cur = ptr->textCursor();
					for(int k = idx + 1; k < act.size(); ++k)
						do_viCmd(act[k], cur);
					ptr->setTextCursor(cur);
					return true;
				}
			}
		}
		return do_action(editor, diffview, act, error);
	};
	for(const auto &tc: g_diffTestCase) {
		gvi = ViStatus();
		gvi.m_currentMode = ViMode::Normal;
		gvi.m_vMode = u' ';
		gvi.m_editor = editor;
		//	期待値の自己整合性チェック（lint）。不正なケースは実行しない
		QString lintError;
		bool lintOK = tc.size() >= 3 && (tc.size() - 3) % 3 == 0;
		int lintStep = -1;	//	lint で落ちたステップ（期待値ペア表示用）
		if( !lintOK )
			lintError = QStringLiteral("malformed test case (item count)");
		for(int s = 0; lintOK && s * 3 + 2 < tc.size(); ++s) {
			if( !lint_diff_pair(tc[s * 3 + 1], tc[s * 3 + 2], lintError) ) {
				lintOK = false;
				lintStep = s;
			}
		}
		if( !lintOK ) {
			++total_tested;
			do_output(QString("\n%1:\n[FAILED #%2] lint: %3\n").arg(tc.isEmpty() ? QStringLiteral("(unnamed)") : tc[0]).arg(++total_failed).arg(lintError));
			if( lintStep >= 0 ) {
				do_output("Expected state (left):\n" + tc[lintStep * 3 + 1]);
				do_output("Expected state (right):\n" + tc[lintStep * 3 + 2]);
			}
			continue;
		}
		//do_output(tc[0] + "\n");
		for(int i = 0; i < tc.size();) {
			++total_tested;
			if( i == 0 ) {
				do_output("\n" + tc[0]);
				set_text(editor, tc[++i]);
				set_text(diffview, tc[++i]);
				++i;
			} else {
				QString error;
				if( !runDiffAction(tc[i], error) ) {
					do_output(QString("\n[FAILED #%1] invalid action \"%2\": %3\n").arg(++total_failed).arg(tc[i]).arg(error));
					break;
				}
				i += 3;
			}
			do_output(".");
			QCoreApplication::processEvents();
            do_diff();
			QCoreApplication::processEvents();
			bool ok = test_diff_line(editor, tc[i-2], total_failed);
			if( ok )
				ok = test_diff_line(diffview, tc[i-1], total_failed);
			if( !ok ) {
				// 失敗時は期待値も表示する（v0.3 #1398）
				do_output("\nExpected state (left):\n" + tc[i-2]);
				do_output("Expected state (right):\n" + tc[i-1]);
				do_output("\nActual state (left):\n" + dump_diff_side(editor));
				do_output("Actual state (right):\n" + dump_diff_side(diffview));
				break;
			}



			//if( i + 1 >= tc.size() ) break;
		}
	}
	if( m_prefixLabel ) m_prefixLabel->setText(savedPrefix);
	if( m_cmdLine ) m_cmdLine->setText(savedCmdText);
	gvi = savedGvi;
	const double successRate = total_tested > 0 ? (100.0 - total_failed * 100.0 / total_tested) : 0.0;
	QString mess = QString("\n\nTotal: %1 failed / %2 tested. (Success:%3%)")
					.arg(total_failed).arg(total_tested).arg(successRate, 0, 'f', 1);
	statusBar()->showMessage(mess);
	do_output(mess);
}
//----------------------------------------------------------------------
struct SyncTestCase {
    QString m_name;			// テスト名
    QString m_initialText;	// 初期テキスト（'┃' がカーソル位置）
    QString m_previewText;	//	EtoP 同期結果
    QString m_editorText;	//	PtoE 同期結果
};
QList<SyncTestCase> g_syncTestCase = {
	{"Basic", "┃Hello\n", "┃Hello\n", "┃Hello\n"},
	{"Basic > line tail", "Hello┃\n", "Hello┃\n", "Hello┃\n"},
	{"Bold・中間", "ab **bo┃ld** cd\n", "ab bo┃ld cd\n", "ab **bo┃ld** cd\n"},
	{"Bold・開始内側", "ab **┃bold** cd\n", "ab ┃bold cd\n", "ab **┃bold** cd\n"},
	{"Bold・末尾内側", "ab **bold┃** cd\n", "ab bold┃ cd\n", "ab **bold┃** cd\n"},
	{"Bold・行頭", "**┃bold**\n", "┃bold\n", "**┃bold**\n"},
	{"Bold・直前", "ab ┃**bold** cd\n", "ab ┃bold cd\n", ""},
	//{"Bold・直後", "ab **bold**┃ cd\n", "ab bold┃ cd\n", ""},
	{"Bold・直後", "ab **bold**┃ cd\n", "ab bold┃ cd\n", "ab **bold┃** cd\n"},
	{"Bold・全体選択", "ab **《bold┃》** cd\n", "ab 《bold┃》 cd\n", "ab **《bold┃》** cd\n"},
	{"Bold・先頭から選択", "ab **《bold** cd┃》 ef\n", "ab 《bold cd┃》 ef\n", "ab **《bold** cd┃》 ef\n"},
	{"Bold・末尾まで選択", "a《b **bold┃》** cd\n", "a《b bold┃》 cd\n", "a《b **bold┃》** cd\n"},
	{"行末空白・空白直前", "ab┃ \ndef\n", "ab┃\ndef\n", "ab ┃\ndef\n"},
	{"行末空白・空白直後", "ab ┃\ndef\n", "ab┃\ndef\n", "ab ┃\ndef\n"},
	{"List・1項目先頭", "- ┃hoge\n- fuga\n", "┃hoge\nfuga\n", "- ┃hoge\n- fuga\n"},
	{"List・1項目中間", "- ho┃ge\n- fuga\n", "ho┃ge\nfuga\n", "- ho┃ge\n- fuga\n"},
	{"List・2項目先頭", "- hoge\n- ┃fuga\n", "hoge\n┃fuga\n", "- hoge\n- ┃fuga\n"},
	{"List・2項目末尾", "- hoge\n- fuga┃\n", "hoge\nfuga┃\n", "- hoge\n- fuga┃\n"},
	{"List・継続行 直前項目", "- ho┃ge\nここが継続行\n- fuga\n", "ho┃ge\nここが継続行\nfuga\n", "- ho┃ge\nここが継続行\n- fuga\n"},
	{"List・継続行 先頭", "- hoge\n┃ここが継続行\n- fuga\n", "hoge\n┃ここが継続行\nfuga\n", "- hoge\n┃ここが継続行\n- fuga\n"},
	{"List・継続行 中間", "- hoge\nここが継┃続行\n- fuga\n", "hoge\nここが継┃続行\nfuga\n", "- hoge\nここが継┃続行\n- fuga\n"},
	{"List・継続行 次項目", "- hoge\nここが継続行\n- ┃fuga\n", "hoge\nここが継続行\n┃fuga\n", "- hoge\nここが継続行\n- ┃fuga\n"},
	{"List・Bold全体選択", "- **《bold┃》** cd\n", "《bold┃》 cd\n", "- **《bold┃》** cd\n"},
	{"List・Bold直後", "- **bold**┃ cd\n", "bold┃ cd\n", "- **bold┃** cd\n"},
	{"List・2行目 先頭", "- hoge\n┃-fuga\n", "hoge\n┃-fuga\n", "- hoge\n┃-fuga\n"},
	{"List・2行目 -直後", "- hoge\n-┃fuga\n", "hoge\n-┃fuga\n", "- hoge\n-┃fuga\n"},
	{"List・2行目 f直後", "- hoge\n-f┃uga\n", "hoge\n-f┃uga\n", "- hoge\n-f┃uga\n"},
	{"List・2行目 u直後", "- hoge\n-fu┃ga\n", "hoge\n-fu┃ga\n", "- hoge\n-fu┃ga\n"},
	{"List・2行目 末尾", "- hoge\n-fuga┃\n", "hoge\n-fuga┃\n", "- hoge\n-fuga┃\n"},
	{"Heading・空白0・行頭", "┃## hoge\n", "┃hoge\n", "## ┃hoge\n"},
	{"Heading・空白0・先頭", "## ┃hoge\n", "┃hoge\n", "## ┃hoge\n"},
	{"Heading・空白0・中間", "## ho┃ge\n", "ho┃ge\n", "## ho┃ge\n"},
	{"Heading・空白0・末尾", "## hoge┃\n", "hoge┃\n", "## hoge┃\n"},
	{"Heading・空白1・行頭", "┃ ## hoge\n", "┃hoge\n", " ## ┃hoge\n"},
	{"Heading・空白1・先頭", " ## ┃hoge\n", "┃hoge\n", " ## ┃hoge\n"},
	{"Heading・空白1・中間", " ## ho┃ge\n", "ho┃ge\n", " ## ho┃ge\n"},
	{"Heading・空白1・末尾", " ## hoge┃\n", "hoge┃\n", " ## hoge┃\n"},
	{"Heading・空白2・行頭", "┃  ## hoge\n", "┃hoge\n", "  ## ┃hoge\n"},
	{"Heading・空白2・先頭", "  ## ┃hoge\n", "┃hoge\n", "  ## ┃hoge\n"},
	{"Heading・空白2・中間", "  ## ho┃ge\n", "ho┃ge\n", "  ## ho┃ge\n"},
	{"Heading・空白2・末尾", "  ## hoge┃\n", "hoge┃\n", "  ## hoge┃\n"},
	{"Heading・空白3・行頭", "┃   ## hoge\n", "┃hoge\n", "   ## ┃hoge\n"},
	{"Heading・空白3・先頭", "   ## ┃hoge\n", "┃hoge\n", "   ## ┃hoge\n"},
	{"Heading・空白3・中間", "   ## ho┃ge\n", "ho┃ge\n", "   ## ho┃ge\n"},
	{"Heading・空白3・末尾", "   ## hoge┃\n", "hoge┃\n", "   ## hoge┃\n"},
	{"Heading・空白4・行頭", "┃    ## hoge\n", "┃hoge\n", "    ## ┃hoge\n"},
	{"Heading・空白4・先頭", "    ## ┃hoge\n", "┃hoge\n", "    ## ┃hoge\n"},
	{"Heading・空白4・中間", "    ## ho┃ge\n", "ho┃ge\n", "    ## ho┃ge\n"},
	{"Heading・空白4・末尾", "    ## hoge┃\n", "hoge┃\n", "    ## hoge┃\n"},
	//	優先度高テスト拡充（Gemini 提案）：逆方向選択（┃...《）の EtoP / PtoE 同期
	{"逆方向選択・プレーン", "a┃bc《d\n", "a┃bc《d\n", "a┃bc《d\n"},
	{"逆方向選択・Bold全体", "ab **┃bold《** cd\n", "ab ┃bold《 cd\n", "ab **┃bold《** cd\n"},
	{"逆方向選択・Bold跨ぎ", "a┃b **bold** c《d\n", "a┃b bold c《d\n", "a┃b **bold** c《d\n"},
#if 0		//	v0.3 では NPTF, v0.4 で対処予定
	{"f*u**ga・先頭", "┃f*u**ga\n", "┃f*u**ga\n", "┃f*u**ga\n"},
	{"f*u**ga・f直後", "f┃*u**ga\n", "f┃*u**ga\n", "f┃*u**ga\n"},
	{"f*u**ga・u直前", "f*┃u**ga\n", "f*┃u**ga\n", "f*┃u**ga\n"},
	{"f*u**ga・u直後", "f*u┃**ga\n", "f*u┃**ga\n", "f*u┃**ga\n"},
	{"f*u**ga・**の間", "f*u*┃*ga\n", "f*u*┃*ga\n", "f*u*┃*ga\n"},
	{"f*u**ga・g直前", "f*u**┃ga\n", "f*u**┃ga\n", "f*u**┃ga\n"},
	{"f*u**ga・末尾", "f*u**ga┃\n", "f*u**ga┃\n", "f*u**ga┃\n"},
#endif
};
//	カーソル位置と選択範囲を ┃・《・》 表記で描画する（removeCursor で読み戻せる形式）
//	trimTail が真でプレーンテキストが "\n\n" で終わる場合は末尾を1文字落とすが、
//	マーカーが末尾2文字以内にある場合は落とさない（従来の描画と同一にするため）
static QString syncActualText(const QTextCursor &cursor, bool trimTail) {
	QString text = cursor.document()->toPlainText();
	int pos = cursor.position();
	int anchor = cursor.hasSelection() ? cursor.anchor() : -1;
	if( trimTail && text.endsWith("\n\n") && qMax(pos, anchor) <= text.size() - 2 )
		text = text.left(text.size() - 1);
	pos = qBound(0, pos, text.size());
	if( anchor < 0 || anchor == pos ) {
		text.insert(pos, u'┃');
		return text;
	}
	anchor = qBound(0, anchor, text.size());
	if( anchor < pos ) {		//	順方向選択：《 ... ┃》
		text.insert(pos, u'》');
		text.insert(pos, u'┃');
		text.insert(anchor, u'《');
	} else {					//	逆方向選択：┃ ... 《
		text.insert(anchor, u'《');
		text.insert(pos, u'┃');
	}
	return text;
}
void MainWindow::onAction_TestCursorSync() {
	qDebug() << "onAction_TestCursorSync()";
	addTab(QString("QA-%1").arg(++m_QA_tab_number));
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *editor = docWidget->m_editor;
	MarkdownPreview *preview = docWidget->m_preview;
	int total_tested = 0;
	int total_failed = 0;
	do_output("\n");
	do_output("Test cursor synchronization...\n\n");
	int pos, anchor;
	int pos2, anchor2;
	for(int i = 0; i < g_syncTestCase.size(); ++i) {
		do_output(g_syncTestCase[i].m_name + ": ");
		editor->initUndoMgr();
		QTextCursor cursor = editor->textCursor();
		cursor.movePosition(QTextCursor::Start);
		cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
		cursor.insertText(removeCursor(g_syncTestCase[i].m_initialText, pos, anchor));
		//cursor.setPosition(pos);
		//cursor.clearSelection();
		if( anchor >= 0 ) {
			cursor.setPosition(anchor);
			cursor.setPosition(pos, QTextCursor::KeepAnchor);
		} else {
			cursor.setPosition(pos);
			cursor.clearSelection();
		}
		editor->setTextCursor(cursor);
		editor->savePrefferedX(cursor);
		QCoreApplication::processEvents();		//	溜まっているイベント処理
		QString exp = g_syncTestCase[i].m_previewText;	//	期待するプレビューテキスト
		QString text2 = removeCursor(exp, pos2, anchor2);
		exp.replace('\n', "\\n");
		QTextCursor cursor2 = preview->textCursor();
#if 1
		QString after = syncActualText(cursor2, true);		//	実際のプレビューテキスト（選択範囲も描画）
#else
		QString after = cursor2.document()->toPlainText();		//	実際のプレビューテキスト
		after.insert(cursor2.position(), u'┃');
		if( after.endsWith("\n\n") ) after = after.left(after.size() - 1);
#endif
		after.replace('\n', "\\n");
		++total_tested;
		do_output(".");
		if( after != exp ) {
			++total_failed;
			do_output(QString("\n[FAILED #%1] wrong document text.\n").arg(total_failed));
			do_output(QString("Expected: '%1'\n").arg(exp));
			do_output(QString("Actual:   '%1'\n").arg(after));
			continue;
		}
		if( pos2 != cursor2.position() ) {
			++total_failed;
			do_output(QString("\n[FAILED #%1] wrong cursor position.\n").arg(total_failed));
			do_output(QString("Expected: '%1'\n").arg(exp));
			do_output(QString("Actual:   '%1'\n").arg(after));
			continue;
		}
		if( (anchor2 >= 0) != cursor2.hasSelection() || (anchor2 >= 0 && anchor2 != cursor2.anchor()) ) {
			++total_failed;
			do_output(QString("\n[FAILED #%1] wrong selection anchor.\n").arg(total_failed));
			do_output(QString("Expected: '%1'\n").arg(exp));
			do_output(QString("Actual:   '%1'\n").arg(after));
			continue;
		}
		//	PtoE チェック（m_editorText が空ならスキップ）
		if( !g_syncTestCase[i].m_editorText.isEmpty() ) {
			QString expE = g_syncTestCase[i].m_editorText;	//	期待するエディタテキスト
			int pos3, anchor3;
			removeCursor(expE, pos3, anchor3);
			expE.replace('\n', "\\n");
			QTextCursor cursorP = preview->textCursor();
			if( anchor2 >= 0 ) {
				cursorP.setPosition(anchor2);
				cursorP.setPosition(pos2, QTextCursor::KeepAnchor);
			} else {
				cursorP.setPosition(pos2);		//	EtoP 結果位置から逆同期する
				cursorP.clearSelection();
			}
			preview->setTextCursor(cursorP);
			preview->onCursorPosChanged();		//	位置不変だとシグナルが発火しないため直接呼ぶ
			QCoreApplication::processEvents();
			QTextCursor cursorE = editor->textCursor();
			QString afterE = syncActualText(cursorE, false);		//	実際のエディタテキスト（選択範囲も描画）
			afterE.replace('\n', "\\n");
			++total_tested;
			do_output(".");
			if( afterE != expE ) {
				++total_failed;
				do_output(QString("\n[FAILED #%1] wrong editor text (PtoE).\n").arg(total_failed));
				do_output(QString("Expected: '%1'\n").arg(expE));
				do_output(QString("Actual:   '%1'\n").arg(afterE));
				continue;
			}
			if( pos3 != cursorE.position() ) {
				++total_failed;
				do_output(QString("\n[FAILED #%1] wrong editor cursor position (PtoE).\n").arg(total_failed));
				do_output(QString("Expected: '%1'\n").arg(expE));
				do_output(QString("Actual:   '%1'\n").arg(afterE));
				continue;
			}
			if( (anchor3 >= 0) != cursorE.hasSelection() || (anchor3 >= 0 && anchor3 != cursorE.anchor()) ) {
				++total_failed;
				do_output(QString("\n[FAILED #%1] wrong editor selection anchor (PtoE).\n").arg(total_failed));
				do_output(QString("Expected: '%1'\n").arg(expE));
				do_output(QString("Actual:   '%1'\n").arg(afterE));
				continue;
 			}
		}
		do_output("\n");
	}
	const double successRate = total_tested > 0 ? (100.0 - total_failed * 100.0 / total_tested) : 0.0;
	QString mess = QString("\nTotal: %1 failed / %2 tested. (Success:%3%)")
					.arg(total_failed).arg(total_tested).arg(successRate, 0, 'f', 1);
	statusBar()->showMessage(mess);
	do_output(mess);
}
