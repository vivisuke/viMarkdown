#include "ViTest.h"
#include "MainWindow.h"
#include "MarkdownPreview.h"
#include "TextEdit.h"
#include "ViEngine.h"

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMimeData>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QVector>

namespace {
struct ViTestCase {
	QString m_name;
	QString m_initialText;
	QStringList m_steps;
	int m_wrapWidth = 0;
};

const QVector<ViTestCase> kViTestCases = {
	// =========================================================================
	//  h / j / k / l
	// =========================================================================
	{ "Move cursor down (j)",
		"a‖bc\ndef\nghi\n",
		{
			"j", "abc\nd‖ef\nghi\n",
			"j", "abc\ndef\ng‖hi\n",
			"j", "abc\ndef\nghi\n‖"
		}
	},
	{ "Move cursor up (k)",
		"abc\ndef\ng‖hi\n",
		{
			"k", "abc\nd‖ef\nghi\n",
			"k", "a‖bc\ndef\nghi\n",
			"k", "a‖bc\ndef\nghi\n"
		}
	},
	{ "Move vertically through short lines (Column Memory)",
		"lin‖e1\nab\nline3\n",
		{
			"j", "line1\na‖b\nline3\n",
			"j", "line1\nab\nlin‖e3\n",
			"k", "line1\na‖b\nline3\n",
			"k", "lin‖e1\nab\nline3\n"
		}
	},
	{ "h and l boundaries (No wrapping)",
		"abc\n‖def\nghi\n",
		{
			"h", "abc\n‖def\nghi\n",
			"l", "abc\nd‖ef\nghi\n",
			"l", "abc\nde‖f\nghi\n",
			"l", "abc\nde‖f\nghi\n"
		}
	},
	{ "Move right with count (nl)",
		"h‖ello world\n",
		{
			"3l", "hell‖o world\n",
			"5l", "hello wor‖ld\n",
			"5l", "hello worl‖d\n"
		}
	},
	{ "Move left with count (nh)",
		"hello wor‖ld\n",
		{
			"4h", "hello‖ world\n",
			"10h", "‖hello world\n"
		}
	},
	{ "Move down with count (nj)",
		"a‖bc\ndef\nghi\njkl\n",
		{
			"2j", "abc\ndef\ng‖hi\njkl\n",
			"5j", "abc\ndef\nghi\njkl\n‖"
		}
	},
	{ "Move up with count (nk)",
		"abc\ndef\nghi\nj‖kl\n",
		{
			"2k", "abc\nd‖ef\nghi\njkl\n",
			"5k", "a‖bc\ndef\nghi\njkl\n"
		}
	},

	// =========================================================================
	//  w / e / b / W / E / B
	// =========================================================================
	{ "Move forward word (w) - Basic spacing",
		"‖abc def ghi",
		{
			"w", "abc ‖def ghi",
			"w", "abc def ‖ghi",
			"w", "abc def gh‖i"
		}
	},
	{ "Move forward word (w) - Across lines and empty lines",
		"‖abc\n  def\n\nghi",
		{
			"w", "abc\n  ‖def\n\nghi",
			"w", "abc\n  def\n‖\nghi",
			"w", "abc\n  def\n\n‖ghi",
			"w", "abc\n  def\n\ngh‖i"
		}
	},
	{ "Move forward word (w) - Across lines and empty lines(2)",
		"‖abc\n\n\ndef\n",
		{
			"w", "abc\n‖\n\ndef\n",
			"w", "abc\n\n‖\ndef\n",
			"w", "abc\n\n\n‖def\n",
		}
	},
	{ "Move forward word (w) - Punctuation boundaries",
		"‖abc.def!ghi",
		{
			"w", "abc‖.def!ghi",
			"w", "abc.‖def!ghi",
			"w", "abc.def‖!ghi",
			"w", "abc.def!‖ghi",
			"w", "abc.def!gh‖i"
		}
	},
	{ "Move forward multiple words (num w) - Basic counts",
		"‖abc def ghi jkl mno",
		{
			"2w", "abc def ‖ghi jkl mno",
			"2w", "abc def ghi jkl ‖mno",
			"3w", "abc def ghi jkl mn‖o"
		}
	},
	{ "Word motion and gg (2w, gg, 3w)",
		"‖abc def\nxyz hoge\n",
		{
			"2w", "abc def\n‖xyz hoge\n",
			"gg", "‖abc def\nxyz hoge\n",
			"3w", "abc def\nxyz ‖hoge\n"
		}
	},
	{ "Move forward word (w) - Japanese word classes",
		"‖日本語ひらがなカタカナ。漢字",
		{
			"w", "日本語‖ひらがなカタカナ。漢字",
			"w", "日本語ひらがな‖カタカナ。漢字",
			"w", "日本語ひらがなカタカナ‖。漢字",
			"w", "日本語ひらがなカタカナ。‖漢字",
			"w", "日本語ひらがなカタカナ。漢‖字"
		}
	},
	{ "Move forward word (w) - Japanese mixed with alphanumeric and spaces",
		"‖日本語 abc カタカナ 123。ひらがな",
		{
			"w", "日本語 ‖abc カタカナ 123。ひらがな",
			"w", "日本語 abc ‖カタカナ 123。ひらがな",
			"w", "日本語 abc カタカナ ‖123。ひらがな",
			"w", "日本語 abc カタカナ 123‖。ひらがな",
			"w", "日本語 abc カタカナ 123。‖ひらがな",
			"w", "日本語 abc カタカナ 123。ひらが‖な"
		}
	},
	{ "Move right/left (l/h) - Over emoji (surrogate pair)",
		"‖a😀b\n",
		{
			"l", "a‖😀b\n",
			"l", "a😀‖b\n",
			"h", "a‖😀b\n"
		}
	},
	{ "Delete character (x) - Emoji (surrogate pair)",
		"a‖😀b\n",
		{
			"x", "a‖b\n"
		}
	},
	{ "Move forward word (w) - Across emoji",
		"‖a😀b c\n",
		{
			"w", "a‖😀b c\n",
			"w", "a😀‖b c\n",
			"w", "a😀b ‖c\n"
		}
	},
	{ "Move to end of word (e) - Basic spacing",
		"‖abc def ghi",
		{
			"e", "ab‖c def ghi",
			"e", "abc de‖f ghi",
			"e", "abc def gh‖i"
		}
	},
	{ "Move to end of word (e) - Across lines and empty lines",
		"‖abc\n  def\n\nghi",
		{
			"e", "ab‖c\n  def\n\nghi",
			"e", "abc\n  de‖f\n\nghi",
			"e", "abc\n  def\n\ngh‖i"
		}
	},
	{ "Move to end of word (e) - Punctuation boundaries",
		"‖abc.def!ghi",
		{
			"e", "ab‖c.def!ghi",
			"e", "abc‖.def!ghi",
			"e", "abc.de‖f!ghi",
			"e", "abc.def‖!ghi",
			"e", "abc.def!gh‖i"
		}
	},
	{ "Move to end of multiple words (num e) - Basic counts",
		"‖abc def ghi jkl mno",
		{
			"2e", "abc de‖f ghi jkl mno",
			"2e", "abc def ghi jk‖l mno",
			"3e", "abc def ghi jkl mn‖o"
		}
	},
	{ "Move to end of word (e) - Japanese word classes",
		"‖日本語ひらがなカタカナ。漢字",
		{
			"e", "日本‖語ひらがなカタカナ。漢字",
			"e", "日本語ひらが‖なカタカナ。漢字",
			"e", "日本語ひらがなカタカ‖ナ。漢字",
			"e", "日本語ひらがなカタカナ‖。漢字",
			"e", "日本語ひらがなカタカナ。漢‖字"
		}
	},
	{ "Move to end of word (e) - Japanese mixed with alphanumeric and spaces",
		"‖日本語 abc カタカナ 123。ひらがな",
		{
			"e", "日本‖語 abc カタカナ 123。ひらがな",
			"e", "日本語 ab‖c カタカナ 123。ひらがな",
			"e", "日本語 abc カタカ‖ナ 123。ひらがな",
			"e", "日本語 abc カタカナ 12‖3。ひらがな",
			"e", "日本語 abc カタカナ 123‖。ひらがな",
			"e", "日本語 abc カタカナ 123。ひらが‖な"
		}
	},
	{ "Move backward word (b) - Basic spacing",
		"abc def gh‖i",
		{
			"b", "abc def ‖ghi",
			"b", "abc ‖def ghi",
			"b", "‖abc def ghi"
		}
	},
	{ "Move backward word (b) - Across lines and empty lines",
		"abc\n  def\n\ngh‖i",
		{
			"b", "abc\n  def\n\n‖ghi",
			"b", "abc\n  def\n‖\nghi",
			"b", "abc\n  ‖def\n\nghi",
			"b", "‖abc\n  def\n\nghi"
		}
	},
	{ "Move backward word (b) - Punctuation boundaries",
		"abc.def!gh‖i",
		{
			"b", "abc.def!‖ghi",
			"b", "abc.def‖!ghi",
			"b", "abc.‖def!ghi",
			"b", "abc‖.def!ghi",
			"b", "‖abc.def!ghi"
		}
	},
	{ "Move backward multiple words (num b) - Basic counts",
		"abc def ghi jkl mn‖o",
		{
			"2b", "abc def ghi ‖jkl mno",
			"2b", "abc ‖def ghi jkl mno",
			"3b", "‖abc def ghi jkl mno"
		}
	},
	{ "Move backward word (b) - Japanese word classes",
		"日本語ひらがなカタカナ。漢‖字",
		{
			"b", "日本語ひらがなカタカナ。‖漢字",
			"b", "日本語ひらがなカタカナ‖。漢字",
			"b", "日本語ひらがな‖カタカナ。漢字",
			"b", "日本語‖ひらがなカタカナ。漢字",
			"b", "‖日本語ひらがなカタカナ。漢字"
		}
	},
	{ "Move backward word (b) - Japanese mixed with alphanumeric and spaces",
		"日本語 abc カタカナ 123。ひらが‖な",
		{
			"b", "日本語 abc カタカナ 123。‖ひらがな",
			"b", "日本語 abc カタカナ 123‖。ひらがな",
			"b", "日本語 abc カタカナ ‖123。ひらがな",
			"b", "日本語 abc ‖カタカナ 123。ひらがな",
			"b", "日本語 ‖abc カタカナ 123。ひらがな",
			"b", "‖日本語 abc カタカナ 123。ひらがな"
		}
	},
	{ "Move forward WORD (W) - Basic spacing",
		"‖abc def ghi",
		{
			"W", "abc ‖def ghi",
			"W", "abc def ‖ghi",
			"W", "abc def gh‖i"
		}
	},
	{ "Move forward WORD (W) - Punctuation handling",
		"‖foo-bar.baz qux",
		{
			"W", "foo-bar.baz ‖qux",
			"W", "foo-bar.baz qu‖x"
		}
	},
	{ "Move forward WORD (W) - Mixed punctuation and spacing",
		"‖a.b   c,d.e!  f",
		{
			"W", "a.b   ‖c,d.e!  f",
			"W", "a.b   c,d.e!  ‖f",
			"W", "a.b   c,d.e!  ‖f"
		}
	},
	{ "Move to end of WORD (E) - Basic spacing",
		"‖abc def ghi",
		{
			"E", "ab‖c def ghi",
			"E", "abc de‖f ghi",
			"E", "abc def gh‖i",
			"E", "abc def gh‖i"
		}
	},
	{ "Move to end of WORD (E) - Punctuation handling",
		"‖foo-bar.baz qux",
		{
			"E", "foo-bar.ba‖z qux",
			"E", "foo-bar.baz qu‖x"
		}
	},
	{ "Move to end of WORD (E) - Starting inside a WORD",
		"fo‖o-bar.baz   qux",
		{
			"E", "foo-bar.ba‖z   qux",
			"E", "foo-bar.baz   qu‖x"
		}
	},
	{ "Move backward WORD (B) - Basic spacing",
		"abc def gh‖i",
		{
			"B", "abc def ‖ghi",
			"B", "abc ‖def ghi",
			"B", "‖abc def ghi",
			"B", "‖abc def ghi"
		}
	},
	{ "Move backward WORD (B) - Punctuation handling",
		"foo-bar.baz qu‖x",
		{
			"B", "foo-bar.baz ‖qux",
			"B", "‖foo-bar.baz qux"
		}
	},
	{ "Move backward WORD (B) - Starting at the start of a WORD",
		"foo-bar.baz   ‖qux",
		{
			"B", "‖foo-bar.baz   qux"
		}
	},

	// =========================================================================
	//  0 / ^ / $ / % / f / F / t / T / ; / , / + / - / G / gg / d+ / d- / x / X
	// =========================================================================
	{ "Move to start of line (0)",
		"abc d‖ef\n  ghi\n\n",
		{
			"0", "‖abc def\n  ghi\n\n",
			"j", "abc def\n‖  ghi\n\n",
			"l", "abc def\n ‖ ghi\n\n",
			"l", "abc def\n  ‖ghi\n\n",
			"0", "abc def\n‖  ghi\n\n",
			"j", "abc def\n  ghi\n‖\n",
			"0", "abc def\n  ghi\n‖\n"
		}
	},
	{ "Move to first non-blank character (^)",
		"abc d‖ef\n  ghi\n\n",
		{
			"^", "‖abc def\n  ghi\n\n",
			"j", "abc def\n‖  ghi\n\n",
			"^", "abc def\n  ‖ghi\n\n",
			"j", "abc def\n  ghi\n‖\n",
			"^", "abc def\n  ghi\n‖\n"
		}
	},
	{ "Move to end of line ($) and EOL memory",
		"a‖bc\n  defgh\n\nij\n",
		{
			"$", "ab‖c\n  defgh\n\nij\n",
			"j", "abc\n  defg‖h\n\nij\n",
			"j", "abc\n  defgh\n‖\nij\n",
			"j", "abc\n  defgh\n\ni‖j\n",
			"0", "abc\n  defgh\n\n‖ij\n",
			"k", "abc\n  defgh\n‖\nij\n",
			"k", "abc\n‖  defgh\n\nij\n"
		}
	},
	{ "Move to end of line with count (<num>$) and EOL memory",
		"a‖bc\n  defgh\n\nij\n",
		{
			"2$", "abc\n  defg‖h\n\nij\n",
			"k", "ab‖c\n  defgh\n\nij\n",
			"4$", "abc\n  defgh\n\ni‖j\n",
			"0", "abc\n  defgh\n\n‖ij\n",
			"k", "abc\n  defgh\n‖\nij\n",
			"k", "abc\n‖  defgh\n\nij\n",
			"1$", "abc\n  defg‖h\n\nij\n",
			"10$", "abc\n  defgh\n\ni‖j\n",
		}
	},
	{ "Move to end of last line with excessive count (<num>$)",
		"‖aaa\nbbb\n",
		{
			"3$", "aaa\nbb‖b\n",
			"0", "aaa\n‖bbb\n",
			"9$", "aaa\nbb‖b\n",
		}
	},
	{ "Move to end of last line with excessive count (<num>$) - three lines",
		"‖aaa\nbbb\nccc\n",
		{
			"2$", "aaa\nbb‖b\nccc\n",
			"0", "aaa\n‖bbb\nccc\n",
			"4$", "aaa\nbbb\ncc‖c\n",
		}
	},
	{ "Jump to matching bracket (%) - Basic and Search",
		"‖(abc [def] {ghi})\n",
		{
			"%", "(abc [def] {ghi}‖)\n",
			"%", "‖(abc [def] {ghi})\n",
			"l", "(‖abc [def] {ghi})\n",
			"%", "(abc [def‖] {ghi})\n",
			"%", "(abc ‖[def] {ghi})\n",
			"l", "(abc [‖def] {ghi})\n",
			"%", "(abc ‖[def] {ghi})\n",
			"%", "(abc [def‖] {ghi})\n"
		}
	},
	{ "Jump to matching bracket (%) - Nested",
		"‖(abc (def) ghi)\n",
		{
			"%", "(abc (def) ghi‖)\n",
			"%", "‖(abc (def) ghi)\n",
		}
	},
	{ "Jump to matching bracket (%) - Inner Nested",
		"(abc ‖(def) ghi)\n",
		{
			"%", "(abc (def‖) ghi)\n",
			"%", "(abc ‖(def) ghi)\n"
		}
	},
	{ "Find character (f and F) - Basic and Boundary",
		"‖abc def abc def\n",
		{
			"fa", "abc def ‖abc def\n",
			"fd", "abc def abc ‖def\n",
			"Fa", "abc def ‖abc def\n",
			"Fb", "a‖bc def abc def\n",
			"fx", "a‖bc def abc def\n",
			"Fy", "a‖bc def abc def\n"
		}
	},
	{ "Find character (f and F) - Line limitation",
		"‖abc\ndef\n",
		{
			"fd", "‖abc\ndef\n",
			"j",  "abc\n‖def\n",
			"ff", "abc\nde‖f\n",
			"Fa", "abc\nde‖f\n"
		}
	},
	{ "Find character with count ([num]f and [num]F)",
		"‖abc abc abc abc\n",
		{
			"2fa", "abc abc ‖abc abc\n",
			"2fa", "abc abc ‖abc abc\n",
			"1fa", "abc abc abc ‖abc\n",
			"3Fa", "‖abc abc abc abc\n",
			"4Fa", "‖abc abc abc abc\n"
		}
	},
	{ "Find till character (t and T) - Basic and Count",
		"‖abc def abc def\n",
		{
			"td",  "abc‖ def abc def\n",
			"tb",  "abc def ‖abc def\n",
			"2td", "abc def ‖abc def\n",
			"1td", "abc def abc‖ def\n",
			"Ta",  "abc def a‖bc def\n",
			"2Ta", "a‖bc def abc def\n",
			"tx",  "a‖bc def abc def\n",
			"Ty",  "a‖bc def abc def\n"
		}
	},
	{ "Find till character (t and T) - Line limitation",
		"‖abc\ndef\n",
		{
			"td", "‖abc\ndef\n",
			"j",  "abc\n‖def\n",
			"tf", "abc\nd‖ef\n",
			"Ta", "abc\nd‖ef\n"
		}
	},
	{ "Repeat find character (; and ,)",
		"‖abc def abc def\n",
		{
			"fd", "abc ‖def abc def\n",
			";",  "abc def abc ‖def\n",
			",",  "abc ‖def abc def\n",
			";",  "abc def abc ‖def\n",
			"2,", "abc def abc ‖def\n",
			"1,", "abc ‖def abc def\n",
			"Fa", "‖abc def abc def\n",
			"l",  "a‖bc def abc def\n",
			";",  "‖abc def abc def\n",
			",",  "abc def ‖abc def\n",
			"2;", "abc def ‖abc def\n"
		}
	},
	{ "Basic + command",
		"first‖ line\n"
		"second line\n",
		{
			"+", "first line\n"
			     "‖second line\n",
		}
	},
	{ "+ command with indentation (skips whitespace)",
		"first line\n"
		"  ‖second line\n"
		"    third line\n",
		{
			"+", "first line\n"
			     "  second line\n"
			     "    ‖third line\n",
		}
	},
	{ "+ command with count (2+)",
		"‖line1\n"
		"line2\n"
		"line3\n"
		"line4\n",
		{
			"2+", "line1\n"
			      "line2\n"
			      "‖line3\n"
			      "line4\n",
		}
	},
	{ "+ command at the last line",
		"first line\n"
		"sec‖ond line",
		{
			"+", "first line\n"
			     "sec‖ond line",
		}
	},
	{ "Basic - command",
		"first line\n"
		"sec‖ond line\n",
		{
			"-", "‖first line\n"
			     "second line\n",
		}
	},
	{ "- command with indentation (skips whitespace)",
		"    first line\n"
		"  second line\n"
		"thi‖rd line\n",
		{
			"-", "    first line\n"
			     "  ‖second line\n"
			     "third line\n",
		}
	},
	{ "- command with count (2-)",
		"line1\n"
		"line2\n"
		"line3\n"
		"li‖ne4\n",
		{
			"2-", "line1\n"
			      "‖line2\n"
			      "line3\n"
			      "line4\n",
		}
	},
	{ "- command at the first line",
		"fi‖rst line\n"
		"second line\n",
		{
			"-", "fi‖rst line\n"
			     "second line\n",
		}
	},
	{ "Basic G command (jump to last line)",
		"‖first line\n"
		"second line\n"
		"third line\n",
		{
			"G", "first line\n"
			     "second line\n"
			     "‖third line\n",
		}
	},
	{ "G command with indentation (skips leading whitespace)",
		"first ‖line\n"
		"second line\n"
		"    third indented line\n",
		{
			"G", "first line\n"
			     "second line\n"
			     "    ‖third indented line\n",
		}
	},
	{ "G command on the last line (stays at last line)",
		"first line\n"
		"second ‖line\n",
		{
			"G", "first line\n"
			     "‖second line\n",
		}
	},
	{ "Basic gg command (jump to first line)",
		"first line\n"
		"second line\n"
		"thi‖rd line\n",
		{
			"gg", "‖first line\n"
			      "second line\n"
			      "third line\n",
		}
	},
	{ "gg command with indentation (skips leading whitespace)",
		"    first indented line\n"
		"second line\n"
		"thi‖rd line\n",
		{
			"gg", "    ‖first indented line\n"
			      "second line\n"
			      "third line\n",
		}
	},
	{ "gg command on the first line (stays at first line)",
		"first ‖line\n"
		"second line\n",
		{
			"gg", "‖first line\n"
			      "second line\n",
		}
	},
	{ "1G command (jump to first line)",
		"first line\n"
		"second line\n"
		"thi‖rd line\n",
		{
			"1G", "‖first line\n"
			      "second line\n"
			      "third line\n",
		}
	},
	{ "G with line number ([num]G)",
		"first line\n"
		"second line\n"
		"third line\n"
		"fou‖rth line\n",
		{
			"2G", "first line\n"
			      "‖second line\n"
			      "third line\n"
			      "fourth line\n",
		}
	},
	{ "[num]G exceeding line count (clamps to last line)",
		"‖first line\n"
		"second line\n"
		"third line\n",
		{
			"100G", "first line\n"
			        "second line\n"
			        "‖third line\n",
		}
	},
	{ "[num]gg (jump to specific line with gg)",
		"‖first line\n"
		"second line\n"
		"third line\n"
		"fourth line\n",
		{
			"3gg", "first line\n"
			       "second line\n"
			       "‖third line\n"
			       "fourth line\n",
		}
	},
	{ "[num]gg exceeding line count (clamps to last line)",
		"‖first line\n"
		"second line\n"
		"third line\n",
		{
			"50gg", "first line\n"
			        "second line\n"
			        "‖third line\n",
		}
	},
	{ "d+ command (deletes current and next line)",
		"first\n"
		"sec‖ond\n"
		"third\n"
		"fourth\n",
		{
			"d+", "first\n"
			      "‖fourth\n",
		}
	},
	{ "d- command (deletes current and previous line)",
		"first\n"
		"second\n"
		"thi‖rd\n"
		"fourth\n",
		{
			"d-", "first\n"
			      "‖fourth\n",
		}
	},
	{ "Delete character under cursor (x) - Basic",
		"a‖bc\n",
		{
			"x", "a‖c\n",
			"x", "‖a\n"
		}
	},
	{ "Delete multiple characters (num x) - With count",
		"‖abcdef\n",
		{
			"3x", "‖def\n",
			"5x", "‖\n"
		}
	},
	{ "Anchor test",
		"‖abcdef\n",
		{
			"vl", "《a‖b》cdef\n",
			"x", "‖cdef\n",
			"u", "‖abcdef\n",
			"3lvh", "ab《‖cd》ef\n",
			"x", "ab‖ef\n",
		}
	},
	{ "Delete character before cursor (X) - Basic",
		"abc‖d\n",
		{
			"X", "ab‖d\n",
			"X", "a‖d\n",
			"X", "‖d\n",
			"X", "‖d\n"
		}
	},
	{ "Delete character before cursor (X) - Japanese",
		"あいう‖え\n",
		{
			"X", "あい‖え\n",
			"X", "あ‖え\n",
			"X", "‖え\n",
			"X", "‖え\n"
		}
	},
	{ "Delete character before cursor (X) - Count",
		"abcde‖f\n",
		{
			"2X", "abc‖f\n",
			"5X", "‖f\n"
		}
	},
	{ "Delete character under cursor (x) - Japanese",
		"あ‖いうえ\n",
		{
			"x", "あ‖うえ\n",
			"2x", "‖あ\n"
		}
	},
	{ "Delete character under cursor (x) - Empty line",
		"abc\n‖\ndef\n",
		{
			"x", "abc\n‖\ndef\n"
		}
	},

	// =========================================================================
	//  D / ~ / i / a / I / A / s / C / o / O / J / >> / <<
	// =========================================================================
	{ "Basic D command (delete from cursor to end of line)",
		"first ‖second third\n"
		"second line\n",
		{
			"D", "first‖ \n"
			     "second line\n",
		}
	},
	{ "D command in middle of word",
		"abc‖def ghi\n"
		"next line\n",
		{
			"D", "ab‖c\n"
			     "next line\n",
		}
	},
	{ "D command at start of line (clears line content, keeps newline)",
		"‖first line\n"
		"second line\n",
		{
			"D", "‖\n"
			     "second line\n",
		}
	},
	{ "D command at end of line (deletes last character)",
		"first lin‖e\n"
		"second line\n",
		{
			"D", "first li‖n\n"
			     "second line\n",
		}
	},
	{ "D command on empty line (no-op)",
		"first line\n"
		"‖\n"
		"third line\n",
		{
			"D", "first line\n"
			     "‖\n"
			     "third line\n",
		}
	},
	{ "D command with Japanese multibyte characters",
		"あいう‖えおかき\n"
		"二行目\n",
		{
			"D", "あい‖う\n"
			     "二行目\n",
		}
	},
	{ "D command undo",
		"first ‖second third\n"
		"second line\n",
		{
			"D", "first‖ \n"
			     "second line\n",
			"u", "first ‖second third\n"
			     "second line\n",
		}
	},
	{ "D command repeat with dot",
		"abc‖def\n"
		"123456\n",
		{
			"D", "ab‖c\n"
			     "123456\n",
			"j", "abc\n"
			     "12‖3456\n",
			".", "abc\n"
			     "1‖2\n",
		}
	},
	{ "D command with count (2D: deletes current cursor to next line end)",
		"first ‖second\n"
		"third fourth\n"
		"fifth line\n",
		{
			"2D", "first‖ \n"
			      "fifth line\n",
		}
	},
	{ "Toggle case (~) - Basic",
		"‖hello\n",
		{
			"~", "H‖ello\n",
			"~", "HE‖llo\n",
			"~", "HEL‖lo\n"
		}
	},
	{ "Toggle case (~) - Uppercase to lowercase",
		"‖WORLD\n",
		{
			"~", "w‖ORLD\n",
			"~", "wo‖RLD\n"
		}
	},
	{ "Toggle case (~) - End of line",
		"a‖b\n",
		{
			"~", "a‖B\n",
			"~", "a‖b\n"
		}
	},
	{ "Toggle case (~) - Non-alphabet characters",
		"‖1. a\n",
		{
			"~", "1‖. a\n",
			"~", "1.‖ a\n",
			"~", "1. ‖a\n",
			"~", "1. ‖A\n"
		}
	},
	{ "Toggle case (~) - Multibyte characters",
		"‖あa\n",
		{
			"~", "あ‖a\n",
			"~", "あ‖A\n"
		}
	},
	{ "Toggle case (~) - With count",
		"‖hello world\n",
		{
			"3~", "HEL‖lo world\n",
			"2~", "HELLO‖ world\n"
		}
	},
	{ "Toggle case (~) - Count exceeds line end",
		"he‖llo\n",
		{
			"10~", "heLL‖O\n"
		}
	},
	{ "Toggle case (~) - Empty line",
		"‖\n",
		{
			"~", "‖\n"
		}
	},
	{ "Toggle case (~) - Dot repeat",
		"‖abc\n",
		{
			"~", "A‖bc\n",
			".", "AB‖c\n",
			".", "AB‖C\n"
		}
	},
	{ "Toggle case (~) - Undo and Redo",
		"‖abc\n",
		{
			"~", "A‖bc\n",
			"u", "‖abc\n"
		}
	},
	{ "Basic i command", "‖\n",
		{
			"iabc", "ab‖c\n",
		}
	},
	{ "Insert in middle of line", "ab‖c\n",
		{
			"ixyz", "abxy‖zc\n",
		}
	},
	{ "Insert with count ([num]i)", "‖\n",
		{
			"3ix", "xx‖x\n",
			"u", "‖\n",
			"3iabc", "abcabcab‖c\n",
			"u", "‖\n",
			"1iabc", "ab‖c\n"
		}
	},
	{ "Insert with count in middle of line", "de‖f\n",
		{
			"2ix", "dex‖xf\n",
		}
	},
	{ "Basic a command", "‖\n",
		{
			"aabc", "ab‖c\n",
		}
	},
	{ "Append in middle of line", "ab‖c\n",
		{
			"axyz", "abcxy‖z\n",
		}
	},
	{ "Append with count ([num]a)", "‖\n",
		{
			"3ax", "xx‖x\n",
			"u", "‖\n",
			"2axyz", "xyzxy‖z\n"
		}
	},
	{ "Append with count in middle of line", "a‖b\n",
		{
			"2axyz", "abxyzxy‖z\n",
		}
	},
	{ "Basic I command", "  abc‖ def\n",
		{
			"Ixyz", "  xy‖zabc def\n",
		}
	},
	{ "I command without leading spaces", "abc‖ def\n",
		{
			"Ixyz", "xy‖zabc def\n",
		}
	},
	{ "I command with count ([num]I)", "  ab‖c\n",
		{
			"3Ix", "  xx‖xabc\n",
			"u", "  ‖abc\n",
			"2Ixyz", "  xyzxy‖zabc\n"
		}
	},
	{ "Basic A command", "ab‖c\n",
		{
			"Axyz", "abcxy‖z\n",
		}
	},
	{ "A command on empty line", "‖\n",
		{
			"Axyz", "xy‖z\n",
		}
	},
	{ "A command with count ([num]A)", "ab‖c\n",
		{
			"3Ax", "abcxx‖x\n",
			"u", "ab‖c\n",
			"2Axyz", "abcxyzxy‖z\n"
		}
	},
	{ "Basic s command",
		"a‖bc\n",
		{
			"sxyz", "axy‖zc\n",
		}
	},
	{ "s command with count",
		"a‖bc\n",
		{
			"2sxyz", "axy‖z\n",
		}
	},
	{ "s command with large count",
		"a‖bc\n",
		{
			"5sxyz", "axy‖z\n",
		}
	},
	{ "s command at end of line",
		"ab‖c\n",
		{
			"sxyz", "abxy‖z\n",
		}
	},
	{ "s command on empty line",
		"‖\n",
		{
			"sxyz", "xy‖z\n",
		}
	},
	{ "Basic C command",
		"a‖bc\n",
		{
			"Cxyz", "axy‖z\n",
		}
	},
	{ "C command at start of line",
		"‖abc\n",
		{
			"Cxyz", "xy‖z\n",
		}
	},
	{ "C command at end of line",
		"ab‖c\n",
		{
			"Cxyz", "abxy‖z\n",
		}
	},
	{ "C command on empty line",
		"‖\n",
		{
			"Cxyz", "xy‖z\n",
		}
	},
	{ "C command with count",
		"a‖bc\ndef\nghi\n",
		{
			"2Cxyz", "axy‖z\nghi\n",
		}
	},
	{ "Basic o command (open line below)",
		"first ‖line\n"
		"second line\n",
		{
			"o", "first line\n"
			     "‖\n"
			     "second line\n",
		}
	},
	{ "Basic O command (open line above)",
		"first line\n"
		"second ‖line\n",
		{
			"O", "first line\n"
			     "‖\n"
			     "second line\n",
		}
	},
	{ "o command at the last line",
		"first line\n"
		"last ‖line\n",
		{
			"o", "first line\n"
			     "last line\n"
			     "‖\n",
		}
	},
	{ "O command at the first line",
		"first ‖line\n"
		"second line\n",
		{
			"O", "‖\n"
			     "first line\n"
			     "second line\n",
		}
	},
	{ "o command with whitespace autoindent",
		"    first indented ‖line\n"
		"second line\n",
		{
			"oX", "    first indented line\n"
			     "    ‖X\n"
			     "second line\n",
		}
	},
	{ "O command with whitespace autoindent",
		"first line\n"
		"    second indented ‖line\n",
		{
			"OX", "first line\n"
			     "    ‖X\n"
			     "    second indented line\n",
		}
	},
	{ "o command with Markdown list item (- hoge)",
		"- first ‖item\n"
		"- second item\n",
		{
			"oXXX", "- first item\n"
			     "- XX‖X\n"
			     "- second item\n",
		}
	},
	{ "O command with Markdown list item (- hoge)",
		"- first item\n"
		"- second ‖item\n",
		{
			"OXXX", "- first item\n"
			     "- XX‖X\n"
			     "- second item\n",
		}
	},
	{ "o command with nested Markdown list item (  - child)",
		"  - nested ‖child\n"
		"next line\n",
		{
			"oXYZ", "  - nested child\n"
			     "  - XY‖Z\n"
			     "next line\n",
		}
	},
	{ "O command with nested Markdown list item (  - child)",
		"first line\n"
		"  - nested ‖child\n",
		{
			"OXYZ", "first line\n"
			     "  - XY‖Z\n"
			     "  - nested child\n",
		}
	},
	{ "o command undo",
		"- item ‖one\n"
		"- item two\n",
		{
			"oX", "- item one\n"
			     "- ‖X\n"
			     "- item two\n",
			"u", "- item on‖e\n"
			     "- item two\n",
		}
	},
	{ "Join lines (J) - Basic",
		"‖hello\nworld\n",
		{
			"J", "hello‖ world\n"
		}
	},
	{ "Join lines (J) - Trim indentation",
		"‖foo\n    bar\n\tbaz\n",
		{
			"J", "foo‖ bar\n\tbaz\n",
			"J", "foo bar‖ baz\n"
		}
	},
	{ "Join lines (J) - Trailing space on first line",
		"‖hello \nworld\n",
		{
			"J", "hello‖ world\n"
		}
	},
	{ "Join lines (J) - Next line is empty",
		"‖first\n\nsecond\n",
		{
			"J", "first‖\nsecond\n"
		}
	},
	{ "Join lines (J) - Current line is empty",
		"‖\n  second\n",
		{
			"J", "‖second\n"
		}
	},
	{ "Join lines (J) - Consecutive joins",
		"‖line1\nline2\nline3\n",
		{
			"J", "line1‖ line2\nline3\n",
			"J", "line1 line2‖ line3\n"
		}
	},
	{ "Join lines (J) - With count (3J)",
		"‖line1\nline2\nline3\nline4\n",
		{
			"3J", "line1‖ line2 line3\nline4\n"
		}
	},
	{ "Join lines (J) - Count exceeds buffer lines",
		"‖line1\nline2\nline3\n",
		{
			"10J", "line1‖ line2 line3\n"
		}
	},
	{ "Join lines (J) - Last line (No-op)",
		"line1\n‖line2",
		{
			"J", "line1\n‖line2"
		}
	},
	{ "Join lines (J) - Single line buffer (No-op)",
		"‖single line",
		{
			"J", "‖single line"
		}
	},
	{ "Join lines (J) - Dot repeat",
		"‖1\n2\n3\n4\n",
		{
			"J", "1‖ 2\n3\n4\n",
			".", "1 2‖ 3\n4\n"
		}
	},
	{ "Join lines (J) - Undo",
		"‖foo\nbar\n",
		{
			"J", "foo‖ bar\n",
			"u", "fo‖o\nbar\n"
		}
	},
	{ "Indent line (>>) - Basic",
		"‖hello\n",
		{
			">>", "  ‖hello\n"
		}
	},
	{ "Indent line (>>) - Cursor in middle of line",
		"he‖llo\n",
		{
			">>", "  ‖hello\n"
		}
	},
	{ "Indent line (>>) - Preserve existing indent",
		"  ‖hello\n",
		{
			">>", "    ‖hello\n"
		}
	},
	{ "Indent line with count (2>>)",
		"‖aaa\nbbb\nccc\n",
		{
			"2>>", "  ‖aaa\n  bbb\nccc\n"
		}
	},
	{ "Indent line with count (3>>)",
		"aaa\n‖bbb\nccc\nddd\n",
		{
			"3>>", "aaa\n  ‖bbb\n  ccc\n  ddd\n"
		}
	},
	{ "Indent line (>>) - Undo and Redo",
		"‖hello\n",
		{
			">>", "  ‖hello\n",
			"u",  "‖hello\n",
			"U",  "  ‖hello\n"
		}
	},
	{ "Indent line with count (2>>) - Undo and Redo",
		"‖aaa\nbbb\n",
		{
			"2>>", "  ‖aaa\n  bbb\n",
			"u",   "‖aaa\nbbb\n",
			"U",   "  ‖aaa\n  bbb\n"
		}
	},
	{ "Indent line (>>) - Dot repeat",
		"‖hello\n",
		{
			">>", "  ‖hello\n",
			".",  "    ‖hello\n"
		}
	},
	{ "Unindent line (<<) - Basic",
		"  ‖hello\n",
		{
			"<<", "‖hello\n"
		}
	},
	{ "Unindent line (<<) - Already at column 0 (No-op)",
		"‖hello\n",
		{
			"<<", "‖hello\n"
		}
	},
	{ "Unindent line (<<) - Odd spaces (1 space left)",
		" ‖hello\n",
		{
			"<<", "‖hello\n"
		}
	},
	{ "Unindent line (<<) - Deep indent",
		"    ‖hello\n",
		{
			"<<", "  ‖hello\n"
		}
	},
	{ "Unindent line with count (2<<)",
		"    ‖aaa\n  bbb\nccc\n",
		{
			"2<<", "  ‖aaa\nbbb\nccc\n"
		}
	},
	{ "Unindent line (<<) - Undo and Redo",
		"  ‖hello\n",
		{
			"<<", "‖hello\n",
			"u",  "  ‖hello\n",
			"U",  "‖hello\n"
		}
	},
	{ "Unindent line with count (2<<) - Undo and Redo",
		"  ‖aaa\n  bbb\n",
		{
			"2<<", "‖aaa\nbbb\n",
			"u",   "  ‖aaa\n  bbb\n",
			"U",   "‖aaa\nbbb\n"
		}
	},

	// =========================================================================
	//  dw / dd / dh / dl / dj / dk
	// =========================================================================
	{ "Delete word (dw) - Basic",
		"‖abc def ghi\n",
		{
			"dw", "‖def ghi\n",
			"dw", "‖ghi\n"
		}
	},
	{ "Delete word with counts (2dw, d2w, 2d2w)",
		"‖w1 w2 w3 w4 w5 w6 w7 w8 w9\n",
		{
			"2dw",  "‖w3 w4 w5 w6 w7 w8 w9\n",
			"d2w",  "‖w5 w6 w7 w8 w9\n",
			"2d2w", "‖w9\n"
		}
	},
	{ "Delete word at end of line (dw)",
		"hello ‖world\n",
		{
			"dw", "hello‖ \n"
		}
	},
	{ "Delete word on newline (dw)",
		"first\n‖\nsecond\n",
		{
			"dw", "first\n‖second\n"
		}
	},
	{ "Delete words across lines (<num>dw)",
		"‖foo bar\nbaz qux\n",
		{
			"3dw", "‖qux\n"
		}
	},
	{ "Basic dd command",
		"first\n"
		"sec‖ond\n"
		"third\n",
		{
			"dd", "first\n"
			      "‖third\n",
		}
	},
	{ "dd at the last line",
		"first\n"
		"second\n"
		"thi‖rd\n",
		{
			"dd", "first\n"
			      "‖second\n",
		}
	},
	{ "dd at the last line without trailing newline",
		"first\n"
		"second\n"
		"thi‖rd",
		{
			"dd", "first\n"
			      "‖second\n",
		}
	},
	{ "dd on single line document",
		"hel‖lo\n",
		{
			"dd", "‖",
		}
	},
	{ "dd with count (3dd)",
		"‖line1\n"
		"line2\n"
		"line3\n"
		"line4\n",
		{
			"3dd", "‖line4\n",
		}
	},
	{ "dd with count exceeding remaining lines",
		"line1\n"
		"li‖ne2\n"
		"line3\n",
		{
			"5dd", "‖line1\n",
		}
	},
	{ "dd repeat with dot",
		"‖line1\n"
		"line2\n"
		"line3\n",
		{
			"dd", "‖line2\n"
			      "line3\n",
			".",  "‖line3\n",
		}
	},
	{ "dd undo",
		"first\n"
		"sec‖ond\n"
		"third\n",
		{
			"dd", "first\n"
			      "‖third\n",
			"u",  "first\n"
			      "‖second\n"
			      "third\n",
		}
	},
	{ "dd with count undo",
		"‖line1\n"
		"line2\n"
		"line3\n"
		"line4\n",
		{
			"3dd", "‖line4\n",
			"u",   "‖line1\n"
			       "line2\n"
			       "line3\n"
			       "line4\n",
		}
	},
	{ "dd and put (paste linewise)",
		"fi‖rst\n"
		"second\n"
		"third\n",
		{
			"dd", "‖second\n"
			      "third\n",
			"p",  "second\n"
			      "‖first\n"
			      "third\n",
		}
	},
	{ "dw and put (characterwise p)",
		"a ‖word in line\n",
		{
			"dw", "a ‖in line\n",
			"p",  "a iword‖ n line\n",
		}
	},
	{ "dw and Put (characterwise P)",
		"a ‖word in line\n",
		{
			"dw", "a ‖in line\n",
			"P",  "a word‖ in line\n",
		}
	},
	{ "de and put (characterwise p)",
		"‖abc def\n",
		{
			"de", "‖ def\n",
			"l",  " ‖def\n",
			"p",  " dab‖cef\n",
		}
	},
	{ "Basic dh command",
		"a‖bc\n",
		{
			"dh", "‖bc\n",
		}
	},
	{ "dh at the beginning of line",
		"‖abc\n",
		{
			"dh", "‖abc\n",
		}
	},
	{ "dh with count (3dh)",
		"abcd‖efg\n",
		{
			"3dh", "a‖efg\n",
		}
	},
	{ "dh with double count (2d2h = 4 characters)",
		"abcdef‖g\n",
		{
			"2d2h", "ab‖g\n",
		}
	},
	{ "Basic dl command",
		"a‖bc\n",
		{
			"dl", "a‖c\n",
		}
	},
	{ "dl with count (3dl)",
		"a‖bcdefg\n",
		{
			"3dl", "a‖efg\n",
		}
	},
	{ "dl with double count (3d2l = 6 characters)",
		"a‖bcdefghijk\n",
		{
			"3d2l", "a‖hijk\n",
		}
	},
	{ "dl at the end of line",
		"ab‖c\n",
		{
			"dl", "a‖b\n",
		}
	},
	{ "Basic dj command (deletes 2 lines: current and below)",
		"first\n"
		"sec‖ond\n"
		"third\n"
		"fourth\n",
		{
			"dj", "first\n"
			      "‖fourth\n",
		}
	},
	{ "dj with count (d2j = deletes 3 lines)",
		"first\n"
		"sec‖ond\n"
		"third\n"
		"fourth\n"
		"fifth\n",
		{
			"d2j", "first\n"
			       "‖fifth\n",
		}
	},
	{ "dj with double count (2d2j = 4 lines down, deletes 5 lines)",
		"line1\n"
		"li‖ne2\n"
		"line3\n"
		"line4\n"
		"line5\n"
		"line6\n"
		"line7\n",
		{
			"2d2j", "line1\n"
			        "‖line7\n",
		}
	},
	{ "dj at the last line",
		"first\n"
		"sec‖ond",
		{
			"dj", "first\n"
			      "sec‖ond",
		}
	},
	{ "Basic dk command (deletes 2 lines: current and above)",
		"first\n"
		"second\n"
		"thi‖rd\n"
		"fourth\n",
		{
			"dk", "first\n"
			      "‖fourth\n",
		}
	},
	{ "dk with count (d2k = deletes 3 lines)",
		"first\n"
		"second\n"
		"third\n"
		"fou‖rth\n"
		"fifth\n",
		{
			"d2k", "first\n"
			       "‖fifth\n",
		}
	},
	{ "dk at the first line",
		"fi‖rst\n"
		"second\n",
		{
			"dk", "fi‖rst\n"
			      "second\n",
		}
	},

	// =========================================================================
	//  d{h,j,k,l} undo / p / P / cw / cc / S / yy / Y / r / u / U / Search / Visual / dG
	// =========================================================================
	{ "dj undo",
		"first\n"
		"sec‖ond\n"
		"third\n"
		"fourth\n",
		{
			"dj", "first\n"
			      "‖fourth\n",
			"u",  "first\n"
			      "‖second\n"
			      "third\n"
			      "fourth\n",
		}
	},
	{ "3d2l undo",
		"a‖bcdefghijk\n",
		{
			"3d2l", "a‖hijk\n",
			"u",    "a‖bcdefghijk\n",
		}
	},
	{ "dd and Put (paste linewise above)",
		"first\n"
		"sec‖ond\n"
		"third\n",
		{
			"dd", "first\n"
			      "‖third\n",
			"P",  "first\n"
			      "‖second\n"
			      "third\n",
		}
	},
	{ "2dd and Put (paste linewise above)",
		"first\n"
		"sec‖ond\n"
		"third\n"
		"fourth\n",
		{
			"2dd", "first\n"
			       "‖fourth\n",
			"P",   "first\n"
			       "‖second\n"
			       "third\n"
			       "fourth\n",
		}
	},
	{ "2dd and put (paste linewise below)",
		"first\n"
		"sec‖ond\n"
		"third\n"
		"fourth\n",
		{
			"2dd", "first\n"
			       "‖fourth\n",
			"p",   "first\n"
			       "fourth\n"
			       "‖second\n"
			       "third\n",
		}
	},
	{ "Delete and .(x <move> .)",
		"a‖bc def\n",
		{
			"x", "a‖c def\n",
			"w", "ac ‖def\n",
			".", "ac ‖ef\n",
		}
	},
	{ "Delete word and .(dw <move> .)",
		"‖abc def ghi j\n",
		{
			"dw", "‖def ghi j\n",
			"w",  "def ‖ghi j\n",
			".",  "def ‖j\n",
		}
	},
	{ "Change word (cw) - Basic",
		"‖abc def ghi\n",
		{
			"cwxyz", "xy‖z def ghi\n",
			"w",     "xyz ‖def ghi\n",
			".",     "xyz xy‖z ghi\n",
		}
	},
	{ "Change word (cw) - Undo",
		"‖abc def\n",
		{
			"cwxyz", "xy‖z def\n",
			"u",     "‖abc def\n",
		}
	},
	{ "Change word (cw) - Basic (delete only)",
		"‖abc def ghi\n",
		{
			"cw", "‖ def ghi\n"
		}
	},
	{ "Change word (cw) - From middle of word",
		"he‖llo world\n",
		{
			"cw", "h‖e world\n"
		}
	},
	{ "Change word (cw) - Single character word",
		"‖a b c\n",
		{
			"cw", "‖ b c\n"
		}
	},
	{ "Change word (cw) - On whitespace",
		"abc  ‖  def\n",
		{
			"cw", "abc ‖ def\n"
		}
	},
	{ "Change word (cw) - Punctuation and symbols",
		"‖foo->bar = 1;\n",
		{
			"cw", "‖->bar = 1;\n"
		}
	},
	{ "Change word (cw) - On symbols",
		"foo‖->bar = 1;\n",
		{
			"cw", "fo‖obar = 1;\n"
		}
	},
	{ "Change word (cw) - Word followed by punctuation",
		"‖hello, world\n",
		{
			"cw", "‖, world\n"
		}
	},
	{ "Change word (cw) - End of line word",
		"foo ‖bar\nnext\n",
		{
			"cw", "foo‖ \nnext\n"
		}
	},
	{ "Change word (cw) and repeat with dot (.)",
		"‖foo bar baz\n",
		{
			"cwnew", "ne‖w bar baz\n",
			"w",     "new ‖bar baz\n",
			".",     "new ne‖w baz\n"
		}
	},
	{ "Change word (cw) - Repeat on different length word",
		"‖a very_long_word end\n",
		{
			"cwtarget", "targe‖t very_long_word end\n",
			"w",        "target ‖very_long_word end\n",
			".",        "target targe‖t end\n"
		}
	},
	{ "Change word (cw) - Repeat from middle of word",
		"he‖llo world\n",
		{
			"cwy", "he‖y world\n",
			"w",   "hey ‖world\n",
			"l",   "hey w‖orld\n",
			".",   "hey w‖y\n"
		}
	},
	{ "Change word (cw) - Empty change repeated",
		"‖abc def ghi\n",
		{
			"cw", "‖ def ghi\n",
			"w",  " ‖def ghi\n",
			".",  "‖  ghi\n"
		}
	},
	{ "Change line (cc) - Basic",
		"‖old line\n",
		{
			"ccnew line", "new lin‖e\n"
		}
	},
	{ "Substitute line (S) - Basic",
		"‖old line\n",
		{
			"Snew line", "new lin‖e\n"
		}
	},
	{ "Change line (cc) - Cursor in middle of line",
		"foo ‖bar baz\n",
		{
			"cctest", "tes‖t\n"
		}
	},
	{ "Change line (cc) - Preserve leading whitespace",
		"    ‖indented text\n",
		{
			"cchello", "    hell‖o\n"
		}
	},
	{ "Substitute line (S) - Preserve tab indentation",
		"\t‖tab indented\n",
		{
			"Shello", "\thell‖o\n"
		}
	},
	{ "Change line (cc) - On empty line",
		"line1\n‖\nline3\n",
		{
			"ccinserted", "line1\ninserte‖d\nline3\n"
		}
	},
	{ "Change line (cc) - With count (2cc)",
		"‖line1\nline2\nline3\n",
		{
			"2ccreplaced", "replace‖d\nline3\n"
		}
	},
	{ "Substitute line (S) - With count (3S)",
		"‖line1\nline2\nline3\nline4\n",
		{
			"3Snew", "ne‖w\nline4\n"
		}
	},
	{ "Change line (cc) - Dot repeat",
		"‖first\nsecond\nthird\n",
		{
			"ccchanged", "change‖d\nsecond\nthird\n"
		}
	},
	{ "Change line (cc) - Undo and Redo",
		"‖original text\n",
		{
			"ccupdated", "update‖d\n",
			"u",         "‖original text\n",
			"U",         "update‖d\n"
		}
	},
	{ "Yank line (yy) - Basic and put below (p)",
		"‖first\nsecond\n",
		{
			"yy", "‖first\nsecond\n",
			"p",  "first\n‖first\nsecond\n"
		}
	},
	{ "Yank line (yy) - Put above (P)",
		"first\n‖second\n",
		{
			"yy", "first\n‖second\n",
			"P",  "first\n‖second\nsecond\n"
		}
	},
	{ "Yank line (yy) - Cursor in middle of line",
		"he‖llo\nworld\n",
		{
			"yy", "he‖llo\nworld\n",
			"p",  "hello\n‖hello\nworld\n"
		}
	},
	{ "Yank line (yy) - At last line",
		"first\n‖last\n",
		{
			"yy", "first\n‖last\n",
			"p",  "first\nlast\n‖last\n"
		}
	},
	{ "Yank line (yy) - With count (2yy)",
		"‖line1\nline2\nline3\n",
		{
			"2yy", "‖line1\nline2\nline3\n",
			"p",   "line1\n‖line1\nline2\nline2\nline3\n"
		}
	},
	{ "Yank line (yy) - Empty line",
		"first\n‖\nthird\n",
		{
			"yy", "first\n‖\nthird\n",
			"p",  "first\n\n‖\nthird\n"
		}
	},
	{ "Yank line (yy) - Preserve indentation",
		"‖  indented\nnext\n",
		{
			"yy", "‖  indented\nnext\n",
			"p",  "  indented\n  ‖indented\nnext\n"
		}
	},
	{ "Yank line (yy) - Does not overwrite dot repeat",
		"‖line1\nline2\nline3\nline4\n",
		{
			"dd", "‖line2\nline3\nline4\n",
			"yy", "‖line2\nline3\nline4\n",
			".",  "‖line3\nline4\n"
		}
	},
	{ "Yank line (Y) - Basic",
		"‖alpha\nbeta\n",
		{
			"Y", "‖alpha\nbeta\n",
			"p", "alpha\n‖alpha\nbeta\n"
		}
	},
	{ "Yank line (Y) - With count (2Y)",
		"‖one\ntwo\nthree\n",
		{
			"2Y", "‖one\ntwo\nthree\n",
			"p",  "one\n‖one\ntwo\ntwo\nthree\n"
		}
	},
	{ "Yank line (Y) - At EOF line without trailing newline",
		"alpha\n‖beta",
		{
			"Y", "alpha\n‖beta",
			"p", "alpha\nbeta\n‖beta\n"
		}
	},
	{ "Yank line (Y) - Empty EOF line",
		"alpha\n‖",
		{
			"Y", "alpha\n‖",
			"p", "alpha\n\n‖\n"
		}
	},
	{ "Yank line (Y) - Completely empty document",
		"‖",
		{
			"Y", "‖",
			"p", "\n‖\n"
		}
	},
	{ "Linewise put (p) - At EOF line without trailing newline",
		"‖abc\nxyz",
		{
			"Y", "‖abc\nxyz",
			"j", "abc\n‖xyz",
			"p", "abc\nxyz\n‖abc\n"
		}
	},
	{ "Yank word (yw) - Paste after cursor",
		"‖foo bar\n",
		{
			"yw", "‖foo bar\n",
			"w",  "foo ‖bar\n",
			"p",  "foo bfoo‖ ar\n"
		}
	},
	{ "Yank to end of word (ye) - Paste after cursor",
		"‖foo bar\n",
		{
			"ye", "‖foo bar\n",
			"w",  "foo ‖bar\n",
			"p",  "foo bfo‖oar\n"
		}
	},
	{ "Yank to end of line (y$) - Paste after cursor",
		"foo ‖bar\n",
		{
			"y$", "foo ‖bar\n",
			"0",  "‖foo bar\n",
			"p",  "fba‖roo bar\n"
		}
	},
	{ "Substitute newline and dot repeat (s <CR> .)",
		"‖abc\ndef\n",
		{
			"s\n", "\n‖bc\ndef\n",
			".",   "\n\n‖c\ndef\n",
			"j",   "\n\nc\n‖def\n",
			".",   "\n\nc\n\n‖ef\n",
		}
	},
	{ "Substitute text+newline and dot repeat (s X<CR> .)",
		"‖abc\ndef\n",
		{
			"sX\n", "X\n‖bc\ndef\n",
			"j",    "X\nbc\n‖def\n",
			".",    "X\nbc\nX\n‖ef\n",
		}
	},
	{ "characterwise put with count (3p)",
		"a‖bc\n",
		{
			"x",  "a‖c\n",
			"3p", "acbb‖b\n",
		}
	},
	{ "characterwise Put with count (3P)",
		"a‖bc\n",
		{
			"x",  "a‖c\n",
			"3P", "abb‖bc\n",
		}
	},
	{ "linewise put with count (3p)",
		"fi‖rst\n"
		"second\n",
		{
			"dd", "‖second\n",
			"3p", "second\n"
			      "‖first\n"
			      "first\n"
			      "first\n",
		}
	},
	{ "linewise Put with count (3P)",
		"first\n"
		"sec‖ond\n",
		{
			"dd", "‖first\n",
			"3P", "‖second\n"
			      "second\n"
			      "second\n"
			      "first\n",
		}
	},
	{ "Basic r command",
		"a‖bc\n",
		{
			"rx", "a‖xc\n",
		}
	},
	{ "r command at the end of line",
		"ab‖c\n",
		{
			"rx", "ab‖x\n",
		}
	},
	{ "r command with count",
		"a‖bcde\n",
		{
			"3rx", "axx‖xe\n",
		}
	},
	{ "r command with Enter (replace with newline)",
		"a‖bc\n",
		{
			"r\n", "a\n‖c\n",
		}
	},
	{ "r command repeat with dot",
		"‖abc\n",
		{
			"rx",  "‖xbc\n",
			"l.",  "x‖xc\n",
		}
	},
	{ "r command undo",
		"a‖bc\n",
		{
			"rx", "a‖xc\n",
			"u",  "a‖bc\n",
		}
	},
	{ "r command with count undo",
		"a‖bcde\n",
		{
			"3rx", "axx‖xe\n",
			"u",   "a‖bcde\n",
		}
	},
	{ "r command multibyte character",
		"あ‖いう\n",
		{
			"rえ", "あ‖えう\n",
		}
	},
	{ "Undo/Redo - Character delete (x)",
		"‖abc\n",
		{
			"x", "‖bc\n",
			"u", "‖abc\n",
			"U", "‖bc\n"
		}
	},
	{ "Undo/Redo - Delete word (dw)",
		"‖foo bar baz\n",
		{
			"dw", "‖bar baz\n",
			"u",  "‖foo bar baz\n",
			"U",  "‖bar baz\n"
		}
	},
	{ "Undo/Redo - Delete line (dd)",
		"line1\n‖line2\nline3\n",
		{
			"dd", "line1\n‖line3\n",
			"u",  "line1\n‖line2\nline3\n",
			"U",  "line1\n‖line3\n"
		}
	},
	{ "Undo/Redo - Multiple steps",
		"‖abcde\n",
		{
			"x", "‖bcde\n",
			"x", "‖cde\n",
			"x", "‖de\n",
			"u", "‖cde\n",
			"u", "‖bcde\n",
			"u", "‖abcde\n",
			"U", "‖bcde\n",
			"U", "‖cde\n",
			"U", "‖de\n"
		}
	},
	{ "Undo/Redo - Branching history",
		"‖abcdef\n",
		{
			"x", "‖bcdef\n",
			"u", "‖abcdef\n",
			"dw", "‖\n",
			"U", "‖\n"
		}
	},
	{ "Undo/Redo - Initial state undo (No-op)",
		"‖initial text\n",
		{
			"u", "‖initial text\n"
		}
	},
	{ "Undo/Redo - Latest state redo (No-op)",
		"‖abc\n",
		{
			"x", "‖bc\n",
			"U", "‖bc\n"
		}
	},
	{ "Undo/Redo - With count (2u, 2U)",
		"‖12345\n",
		{
			"x",  "‖2345\n",
			"x",  "‖345\n",
			"2u", "‖12345\n",
			"2U", "‖345\n"
		}
	},
	{ "Search forward (/) - Basic",
		"c‖at dog cat\n"
		"bird cat fish\n"
		"dog bird\n",
		{
			"/cat", "cat dog ‖cat\nbird cat fish\ndog bird\n",
			"/fish", "cat dog cat\nbird cat ‖fish\ndog bird\n",
		}
	},
	{ "Search forward (/) - Wrap around",
		"cat dog bird\n"
		"fish c‖at\n",
		{
			"/cat", "‖cat dog bird\nfish cat\n",
		}
	},
	{ "Search forward (/) - Not found",
		"abc‖ def\n"
		"ghi\n",
		{
			"/xyz", "abc‖ def\nghi\n",
		}
	},
	{ "Search backward (?) - Basic",
		"cat dog cat\n"
		"bird cat ‖fish\n",
		{
			"?cat", "cat dog cat\nbird ‖cat fish\n",
		}
	},
	{ "Search backward (?) - Wrap around",
		"‖cat dog\n"
		"bird fish\n",
		{
			"?fish", "cat dog\nbird ‖fish\n",
		}
	},
	{ "Search (/) - Case insensitive",
		"d‖og\n"
		"Cat bird\n",
		{
			"/cat", "dog\n‖Cat bird\n",
		}
	},
	{ "Search (/) - Regular expression",
		"d‖og\n"
		"c4t bird\n",
		{
			"/c.t", "dog\n‖c4t bird\n",
		}
	},
	{ "Search (/) - Empty pattern reuses last pattern",
		"c‖at dog cat\n"
		"bird cat fish\n",
		{
			"/cat", "cat dog ‖cat\nbird cat fish\n",
			"l", "cat dog c‖at\nbird cat fish\n",
			"/", "cat dog cat\nbird ‖cat fish\n",
		}
	},
	{ "Search with count (2/) - Second match",
		"c‖at dog cat\n"
		"bird cat fish\n",
		{
			"2/cat", "cat dog cat\nbird ‖cat fish\n",
		}
	},
	{ "Search (/) - Japanese text",
		"あ‖いう\n"
		"かきく あい\n",
		{
			"/あい", "あいう\nかきく ‖あい\n",
		}
	},
	{ "Repeat search (n/N) - After forward search",
		"c‖at dog cat\n"
		"bird cat fish\n",
		{
			"/cat", "cat dog ‖cat\nbird cat fish\n",
			"n", "cat dog cat\nbird ‖cat fish\n",
			"N", "cat dog ‖cat\nbird cat fish\n",
		}
	},
	{ "Repeat search (n/N) - After backward search",
		"cat dog cat\n"
		"bird cat ‖fish\n",
		{
			"?cat", "cat dog cat\nbird ‖cat fish\n",
			"n", "cat dog ‖cat\nbird cat fish\n",
			"N", "cat dog cat\nbird ‖cat fish\n",
		}
	},
	{ "Repeat search (n) - Wrap around",
		"c‖at dog cat\n"
		"bird\n",
		{
			"/cat", "cat dog ‖cat\nbird\n",
			"n", "‖cat dog cat\nbird\n",
		}
	},
	{ "Visual mode",
		"h‖ello\n",
		{
			"v", "h《‖e》llo\n",
			"l", "h《e‖l》lo\n",
		}
	},
	{ "Visual - select and delete (d)",
		"‖abcdef\n",
		{
			"vl", "《a‖b》cdef\n",
			"l", "《ab‖c》def\n",
			"d", "‖def\n",
		}
	},
	{ "Visual - word select (e) and delete",
		"‖foo bar baz\n",
		{
			"ve", "《fo‖o》 bar baz\n",
			"d", "‖ bar baz\n",
		}
	},
	{ "Visual - count and delete (x)",
		"‖abcdef\n",
		{
			"v3l", "《abc‖d》ef\n",
			"x", "‖ef\n",
		}
	},
	{ "Visual - across lines (j) and delete",
		"‖ab\ncd\n",
		{
			"vj", "《ab\n‖c》d\n",
			"d", "‖d\n",
		}
	},
	{ "Visual - $ and 0",
		"abc‖def\n",
		{
			"v$", "abc《de‖f》\n",
			"0", "《‖abcd》ef\n",
			"d", "‖ef\n",
		}
	},
	{ "Visual - yank and paste",
		"‖abc def\n",
		{
			"vey", "‖abc def\n",
			"w", "abc ‖def\n",
			"p", "abc dab‖cef\n",
		}
	},
	{ "Visual - change (c) and undo",
		"‖abcdef\n",
		{
			"vl", "《a‖b》cdef\n",
			"l", "《ab‖c》def\n",
			"cXY", "X‖Ydef\n",
			"u", "‖abcdef\n",
			"U", "XY‖def\n",
		}
	},
	{ "Visual - backward char (h) and delete",
		"abc‖def\n",
		{
			"vh", "ab《‖cd》ef\n",
			"d", "ab‖ef\n",
		}
	},
	{ "Visual - backward word (b) and delete",
		"foo bar ‖baz\n",
		{
			"vb", "foo 《‖bar b》az\n",
			"d", "foo ‖az\n",
		}
	},
	{ "Visual - backward WORD (B) and delete",
		"aaa bbb.‖ccc\n",
		{
			"vB", "aaa 《‖bbb.c》cc\n",
			"d", "aaa ‖cc\n",
		}
	},
	{ "Visual - backward to line start (0) and delete",
		"abc‖def\n",
		{
			"v0", "《‖abcd》ef\n",
			"d", "‖ef\n",
		}
	},
	{ "Visual - backward to first non-blank (^) and delete",
		"  ab‖cd\n",
		{
			"v^", "  《‖abc》d\n",
			"d", "  ‖d\n",
		}
	},
	{ "Visual - backward yank and paste",
		"abc‖def\n",
		{
			"vh", "ab《‖cd》ef\n",
			"y", "ab‖cdef\n",
			"p", "abcc‖ddef\n",
		}
	},
	{ "Visual - backward change (c) with typing",
		"abc‖def\n",
		{
			"vh", "ab《‖cd》ef\n",
			"cXY", "abX‖Yef\n",
		}
	},
	{ "Visual - backward across lines (k) and delete",
		"one\n"
		"t‖wo\n"
		"three\n",
		{
			"vk", "o《‖ne\ntw》o\nthree\n",
			"d", "o‖o\nthree\n",
		}
	},
	{ "Visual - backward count (2h) and delete (x)",
		"abcde‖f\n",
		{
			"v2h", "abc《‖def》\n",
			"x", "ab‖c\n",
		}
	},
	{ "Visual - backward find (F) and delete",
		"a.b.‖c\n",
		{
			"vF.", "a.b《‖.c》\n",
			"d", "a.‖b\n",
		}
	},
	{ "Visual - shrink selection (h) and delete",
		"‖abcdef\n",
		{
			"v2l", "《ab‖c》def\n",
			"h", "《a‖b》cdef\n",
			"d", "‖cdef\n",
		}
	},
	{ "Visual - backward till (T) single char and delete",
		"a.b.‖c\n",
		{
			"vT.", "a.b.《‖c》\n",
			"d", "a.b‖.\n",
		}
	},
	{ "dG with trailing newline (empty EOF line)",
		"one\n"
		"t‖wo\n"
		"three\n",
		{
			"dG", "‖one\n"
		}
	},
	{ "dG on last line with trailing newline (empty EOF line)",
		"one\n"
		"two\n"
		"th‖ree\n",
		{
			"dG", "one\n"
			      "‖two\n"
		}
	},
	{ "dG on last line from line head with trailing newline (empty EOF line)",
		"one\n"
		"two\n"
		"‖three\n",
		{
			"dG", "one\n"
			      "‖two\n"
		}
	},
	{ "dG on last indented line from first non-blank with trailing newline (empty EOF line)",
		"one\n"
		"two\n"
		"  ‖three\n",
		{
			"dG", "one\n"
			      "‖two\n"
		}
	},

	// =========================================================================
	//  末尾改行なし文書 × オペレータ / 演算子＋大文字モーション / f/t / 挿入リピート / Fold / Ex
	// =========================================================================
	{ "No trailing newline - dd on middle line",
		"one\n"
		"t‖wo\n"
		"three",
		{
			"dd", "one\n"
			      "‖three"
		}
	},
	{ "No trailing newline - D on last line",
		"first\n"
		"sec‖ond",
		{
			"D", "first\n"
			     "se‖c"
		}
	},
	{ "No trailing newline - dw on last word",
		"first\n"
		"foo ‖bar",
		{
			"dw", "first\n"
			      "foo‖ "
		}
	},
	{ "No trailing newline - dw across newline into last line",
		"ab‖c\n"
		"def",
		{
			"dw", "a‖b\ndef"
		}
	},
	{ "Delete WORD (dW) - Basic",
		"‖abc def ghi\n",
		{
			"dW", "‖def ghi\n",
			"dW", "‖ghi\n"
		}
	},
	{ "Delete WORD (dW) - WORD with symbols",
		"‖foo-bar.baz qux xyz\n",
		{
			"dW", "‖qux xyz\n",
			"dW", "‖xyz\n"
		}
	},
	{ "Delete to end of WORD (dE) - Basic",
		"‖abc def ghi\n",
		{
			"dE", "‖ def ghi\n",
			"dE", "‖ ghi\n"
		}
	},
	{ "Delete to end of WORD (dE) - WORD with symbols",
		"‖foo-bar.baz qux\n",
		{
			"dE", "‖ qux\n"
		}
	},
	{ "Delete WORD backwards (dB) - Basic",
		"abc def ‖ghi\n",
		{
			"dB", "abc ‖ghi\n",
			"dB", "‖ghi\n"
		}
	},
	{ "Delete WORD backwards (dB) - WORD with symbols",
		"foo-bar.baz ‖qux\n",
		{
			"dB", "‖qux\n"
		}
	},
	{ "Change WORD (cW) - Basic",
		"‖abc def ghi\n",
		{
			"cW", "‖ def ghi\n"
		}
	},
	{ "Delete word backwards (db) - Basic",
		"abc def ‖ghi\n",
		{
			"db", "abc ‖ghi\n",
			"db", "‖ghi\n"
		}
	},
	{ "Delete word backwards (db) - From middle of word",
		"abc de‖f ghi\n",
		{
			"db", "abc ‖f ghi\n"
		}
	},
	{ "Delete word backwards (db) - Punctuation and symbols",
		"foo.bar ‖baz\n",
		{
			"db", "foo.‖baz\n"
		}
	},
	{ "Change word backwards (cb) - Basic",
		"abc def ‖ghi\n",
		{
			"cb", "abc‖ ghi\n"
		}
	},
	{ "Change word backwards (cb) - With typing",
		"abc def ‖ghi\n",
		{
			"cbxyz", "abc xy‖zghi\n"
		}
	},
	{ "Change to end of word (ce) - Basic",
		"‖abc def ghi\n",
		{
			"ce", "‖ def ghi\n"
		}
	},
	{ "Change to end of word (ce) - From middle of word",
		"he‖llo world\n",
		{
			"ce", "h‖e world\n"
		}
	},
	{ "Change to end of word (ce) - Punctuation and symbols",
		"‖foo->bar = 1;\n",
		{
			"ce", "‖->bar = 1;\n"
		}
	},
	{ "Yank word backwards (yb) - Paste after cursor",
		"abc def ‖ghi\n",
		{
			"yb", "abc ‖def ghi\n",
			"p",  "abc ddef‖ ef ghi\n"
		}
	},
	{ "Yank word backwards (yb) - Punctuation and symbols",
		"foo.bar ‖baz\n",
		{
			"yb", "foo.‖bar baz\n",
			"p",  "foo.bbar‖ ar baz\n"
		}
	},
	{ "Delete to line start (d0) - Basic",
		"abc def ‖ghi\n",
		{
			"d0", "‖ghi\n"
		}
	},
	{ "Change to line start (c0) - With typing",
		"abc def ‖ghi\n",
		{
			"c0xyz", "xy‖zghi\n"
		}
	},
	{ "Yank to line start (y0) - Paste after cursor",
		"abc ‖def ghi\n",
		{
			"y0", "‖abc def ghi\n",
			"p",  "aabc‖ bc def ghi\n"
		}
	},
	{ "Delete to first line (dgg) - From middle line",
		"one\n"
		"tw‖o\n"
		"three\n"
		"four\n",
		{
			"dgg", "‖three\n"
			       "four\n"
		}
	},
	{ "Delete to first line (dgg) - From third line",
		"one\n"
		"two\n"
		"thr‖ee\n"
		"four\n",
		{
			"dgg", "‖four\n"
		}
	},
	{ "Yank to last line (yG) - Paste below",
		"‖one\n"
		"two\n"
		"three\n",
		{
			"yG", "‖one\n"
			      "two\n"
			      "three\n",
			"G",  "one\n"
			      "two\n"
			      "‖three\n",
			"p",  "one\n"
			      "two\n"
			      "three\n"
			      "‖one\n"
			      "two\n"
			      "three\n"
		}
	},
	{ "Delete to end of word (de) - Repeated",
		"‖abc def ghi\n",
		{
			"de", "‖ def ghi\n",
			"de", "‖ ghi\n"
		}
	},
	{ "Change WORD (cW) - WORD with symbols",
		"‖foo-bar.baz qux\n",
		{
			"cWxyz", "xy‖z qux\n"
		}
	},
	{ "Change to end of WORD (cE) - Basic",
		"‖abc def ghi\n",
		{
			"cE", "‖ def ghi\n"
		}
	},
	{ "Change to end of WORD (cE) - WORD with symbols",
		"‖foo-bar.baz qux\n",
		{
			"cExyz", "xy‖z qux\n"
		}
	},
	{ "Change WORD backwards (cB) - Basic",
		"abc def ‖ghi\n",
		{
			"cB", "abc‖ ghi\n"
		}
	},
	{ "Change WORD backwards (cB) - With typing",
		"abc def ‖ghi\n",
		{
			"cBxyz", "abc xy‖zghi\n"
		}
	},
	{ "Yank WORD (yW) - Paste after cursor",
		"‖foo bar\n",
		{
			"yW", "‖foo bar\n",
			"W",  "foo ‖bar\n",
			"p",  "foo bfoo‖ ar\n"
		}
	},
	{ "Yank WORD (yW) - WORD with symbols",
		"‖foo-bar baz\n",
		{
			"yW", "‖foo-bar baz\n",
			"W",  "foo-bar ‖baz\n",
			"p",  "foo-bar bfoo-bar‖ az\n"
		}
	},
	{ "Yank to end of WORD (yE) - Paste after cursor",
		"‖foo bar\n",
		{
			"yE", "‖foo bar\n",
			"W",  "foo ‖bar\n",
			"p",  "foo bfo‖oar\n"
		}
	},
	{ "Yank to end of WORD (yE) - WORD with symbols",
		"‖foo-bar baz\n",
		{
			"yE", "‖foo-bar baz\n",
			"W",  "foo-bar ‖baz\n",
			"p",  "foo-bar bfoo-ba‖raz\n"
		}
	},
	{ "Yank WORD backwards (yB) - Paste after cursor",
		"abc def ‖ghi\n",
		{
			"yB", "abc ‖def ghi\n",
			"p",  "abc ddef‖ ef ghi\n"
		}
	},
	{ "Yank WORD backwards (yB) - WORD with symbols",
		"foo-bar.baz ‖qux\n",
		{
			"yB", "‖foo-bar.baz qux\n",
			"p",  "ffoo-bar.baz‖ oo-bar.baz qux\n"
		}
	},
	{ "No trailing newline - x on last character",
		"first\n"
		"secon‖d",
		{
			"x", "first\n"
			     "seco‖n"
		}
	},
	{ "No trailing newline - dd last line and p",
		"first\n"
		"sec‖ond",
		{
			"dd", "‖first\n",
			"p", "first\n"
			     "‖second\n"
		}
	},
	{ "No trailing newline - undo after dd on last line",
		"first\n"
		"sec‖ond",
		{
			"dd", "‖first\n",
			"u", "first\n"
			     "‖second"
		}
	},
	{ "No trailing newline - undo after dd on last line (indented)",
		"first\n"
		"  sec‖ond",
		{
			"dd", "‖first\n",
			"u", "first\n"
			     "  ‖second"
		}
	},
	{ "No trailing newline - dG to end of document",
		"one\n"
		"t‖wo\n"
		"three",
		{
			"dG", "‖one\n"
		}
	},
	{ "No trailing newline - cw on last word",
		"first\n"
		"foo ‖bar",
		{
			"cwxyz", "first\n"
			         "foo xy‖z"
		}
	},
	{ "No trailing newline - >> on last line",
		"first\n"
		"sec‖ond",
		{
			">>", "first\n"
			      "  ‖second"
		}
	},
	{ "No trailing newline - yy on last line and p on first line",
		"first\n"
		"sec‖ond",
		{
			"yy", "first\n"
			      "sec‖ond",
			"k", "fir‖st\n"
			     "second",
			"p", "first\n"
			     "‖second\n"
			     "second"
		}
	},
	{ "No trailing newline - G and gg",
		"‖one\n"
		"two\n"
		"three",
		{
			"G", "one\n"
			     "two\n"
			     "‖three",
			"gg", "‖one\n"
			      "two\n"
			      "three"
		}
	},
	{ "Delete by find (df) - Basic",
		"‖abc.def.ghi\n",
		{
			"df.", "‖def.ghi\n"
		}
	},
	{ "Delete till (dt) - Basic",
		"‖abc.def.ghi\n",
		{
			"dt.", "‖.def.ghi\n"
		}
	},
	{ "Delete by find (df) - With count",
		"‖a.b.c.d\n",
		{
			"d2f.", "‖c.d\n"
		}
	},
	{ "Delete by find (df) - From middle of line",
		"abc.‖def.ghi\n",
		{
			"df.", "abc.‖ghi\n"
		}
	},
	{ "Change by find (cf) - With typing",
		"‖abc.def\n",
		{
			"cf.X", "‖Xdef\n"
		}
	},
	{ "Change till (ct) - With typing",
		"‖abc.def\n",
		{
			"ct.XY", "X‖Y.def\n"
		}
	},
	{ "Yank by find (yf) - Paste after cursor char",
		"‖abc.def\n",
		{
			"yf.", "‖abc.def\n",
			"p",  "aabc‖.bc.def\n"
		}
	},
	{ "Delete by find backwards (dF) - Basic",
		"abc.de‖f\n",
		{
			"dF.", "abc‖f\n"
		}
	},
	{ "Delete by find backwards (dF) - Adjacent target",
		"abc.‖def\n",
		{
			"dF.", "abc‖def\n"
		}
	},
	{ "Delete till backwards (dT) - Basic",
		"abc.de‖f\n",
		{
			"dT.", "abc.‖f\n"
		}
	},
	{ "Change by find backwards (cF) - No typing",
		"abc.de‖f\n",
		{
			"cF.", "ab‖cf\n"
		}
	},
	{ "Yank till backwards (yT) - Paste",
		"abc.de‖f\n",
		{
			"yT.", "abc.‖def\n",
			"p",   "abc.dd‖eef\n"
		}
	},
	{ "Change by find (cf) - Failed find is no-op",
		"‖abc def\n",
		{
			"cfz", "‖abc def\n",
			"x",   "‖bc def\n"
		}
	},
	{ "Delete by find backwards (dF) - Failed find is no-op",
		"abc de‖f\n",
		{
			"dFz", "abc de‖f\n",
			"x",   "abc d‖e\n"
		}
	},
	{ "Delete till (dt) - Adjacent target",
		"‖a.c\n",
		{
			"dt.", "‖.c\n"
		}
	},
	{ "Delete by repeat find (d;) - Repeat twice",
		"‖a.b.c\n",
		{
			"f.", "a‖.b.c\n",
			"0",  "‖a.b.c\n",
			"d;", "‖b.c\n",
			"d;", "‖c\n"
		}
	},
	{ "Delete by find (df) - Target on other line is no-op",
		"‖abc\n"
		"def\n",
		{
			"dff", "‖abc\n"
			       "def\n"
		}
	},
	{ "Yank by find backwards (yF) - Paste",
		"abc.de‖f\n",
		{
			"yF.", "abc‖.def\n",
			"p",   "abc..d‖edef\n"
		}
	},
	{ "Change till backwards (cT) - With typing",
		"abc.de‖f\n",
		{
			"cT.X", "abc.‖Xf\n"
		}
	},
	{ "Delete by find backwards (dF) - With count",
		"a.b.‖c\n",
		{
			"d2F.", "a‖c\n"
		}
	},
	{ "Insert repeat (.) - Basic",
		"‖ab\n"
		"cd\n",
		{
			"ix", "‖xab\ncd\n",
			"j", "xab\n‖cd\n",
			".", "xab\n‖xcd\n",
		}
	},
	{ "Insert repeat (.) - Count insert (3i)",
		"‖\n",
		{
			"3ia", "aa‖a\n",
			".", "aaaa‖aa\n",
		}
	},
	{ "Insert repeat (.) - Count override (2.)",
		"‖ab\n",
		{
			"ix", "‖xab\n",
			"2.", "x‖xxab\n",
		}
	},
	{ "Insert repeat (.) - Append (a)",
		"‖ab\n"
		"cd\n",
		{
			"ax", "a‖xb\ncd\n",
			"j", "axb\nc‖d\n",
			".", "axb\ncd‖x\n",
		}
	},
	{ "Insert repeat (.) - Change with typing (ce)",
		"‖foo bar\n"
		"baz qux\n",
		{
			"ceXY", "X‖Y bar\nbaz qux\n",
			"j", "XY bar\nb‖az qux\n",
			".", "XY bar\nbX‖Y qux\n",
		}
	},
	{ "Insert with newline - Single undo unit",
		"‖\n",
		{
			"iab\ncd", "ab\nc‖d\n",
			"u", "‖\n",
			"U", "ab\nc‖d\n",
		}
	},
	{ "Undo units - Two insert sessions (different lines)",
		"‖ab\n"
		"cd\n",
		{
			"ix", "‖xab\ncd\n",
			"j", "xab\n‖cd\n",
			"iy", "xab\n‖ycd\n",
			"u", "xab\n‖cd\n",
			"u", "‖ab\ncd\n",
		}
	},
	{ "Undo units - Two insert sessions (same line)",
		"‖\n",
		{
			"ia", "‖a\n",
			"Ab", "a‖b\n",
			"u", "‖a\n",
			"u", "‖\n",
		}
	},
	{ "Empty insert - Overwrites dot repeat",
		"‖ab\n",
		{
			"ix", "‖xab\n",
			"i", "‖xab\n",
			".", "‖xab\n",
		}
	},
	{ "Empty insert - No undo step",
		"‖ab\n",
		{
			"ix", "‖xab\n",
			"i", "‖xab\n",
			"u", "‖ab\n",
		}
	},
	{ "Insert repeat (.) - Open line (o)",
		"‖one\n"
		"two\n",
		{
			"oabc", "one\nab‖c\ntwo\n",
			".", "one\nabc\nab‖c\ntwo\n",
		}
	},
	{ "Fold (za) - Fold and unfold a section (v0.3 #1419)",
		"‖# Sec\n"
		"body1\n"
		"body2\n"
		"# Sec2\n"
		"tail\n",
		{
			"za", "‖# Sec\n# Sec2\ntail\n",
			"za", "‖# Sec\nbody1\nbody2\n# Sec2\ntail\n",
		}
	},
	{ "Fold (za) - Nested headings fold together (v0.3 #1419)",
		"‖# H1\n"
		"body1\n"
		"## H2\n"
		"body2\n"
		"# H1b\n"
		"tail\n",
		{
			"za", "‖# H1\n# H1b\ntail\n",
			"za", "‖# H1\nbody1\n## H2\nbody2\n# H1b\ntail\n",
		}
	},
	{ "Fold (za) - Inner fold survives outer unfold (v0.3 #1419)",
		"# H1\n"
		"body1\n"
		"‖## H2\n"
		"body2\n"
		"# H1b\n"
		"tail\n",
		{
			"za", "# H1\nbody1\n‖## H2\n# H1b\ntail\n",
			"gg", "‖# H1\nbody1\n## H2\n# H1b\ntail\n",
			"za", "‖# H1\n# H1b\ntail\n",
			"za", "‖# H1\nbody1\n## H2\n# H1b\ntail\n",
		}
	},
	{ "Fold (zc/zo) - Close and open (v0.3 #1419)",
		"‖# Sec\n"
		"body1\n"
		"# Sec2\n"
		"tail\n",
		{
			"zc", "‖# Sec\n# Sec2\ntail\n",
			"zc", "‖# Sec\n# Sec2\ntail\n",
			"zo", "‖# Sec\nbody1\n# Sec2\ntail\n",
			"zo", "‖# Sec\nbody1\n# Sec2\ntail\n",
		}
	},
	{ "Fold (za) - On a body line does nothing (v0.3 #1419)",
		"# Sec\n"
		"bo‖dy1\n"
		"# Sec2\n"
		"tail\n",
		{
			"za", "# Sec\nbo‖dy1\n# Sec2\ntail\n",
		}
	},
	{ "Fold (za) - Heading without a section does nothing (v0.3 #1419)",
		"‖# H1\n"
		"# H2\n"
		"body\n",
		{
			"za", "‖# H1\n# H2\nbody\n",
		}
	},
	{ "Fold (zM/zR) - Fold all and unfold all (v0.3 #1419)",
		"‖# H1\n"
		"body1\n"
		"# H2\n"
		"body2",
		{
			"zM", "‖# H1\n# H2",
			"zR", "‖# H1\nbody1\n# H2\nbody2",
		}
	},
	{ "Search (/) - Match in folded region unfolds (v0.3 #1416)",
		"‖# Sec\n"
		"needle line\n"
		"body\n"
		"# Sec2\n"
		"tail\n",
		{
			"za", "‖# Sec\n# Sec2\ntail\n",
			"/needle", "# Sec\n‖needle line\nbody\n# Sec2\ntail\n",
		}
	},

	// =========================================================================
	//  Ex commands
	// =========================================================================
	{ "Ex Range - Absolute Line Number (:num)",
		"line 1\nli‖ne 2\nline 3\nline 4\n",
		{
			":3", "line 1\nline 2\n‖line 3\nline 4\n",
			":1", "‖line 1\nline 2\nline 3\nline 4\n"
		}
	},
	{ "Ex Range - Current Line (:.)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":.", "line 1\n‖line 2\nline 3\n"
		}
	},
	{ "Ex Range - End of File (:$ and :%)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":$", "line 1\nline 2\n‖line 3\n",
			":%", "line 1\nline 2\n‖line 3\n"
		}
	},
	{ "Ex Range - Relative Offsets (:+-)",
		"line 1\nline 2\nli‖ne 3\nline 4\nline 5\n",
		{
			":+2", "line 1\nline 2\nline 3\nline 4\n‖line 5\n",
			":-3", "line 1\n‖line 2\nline 3\nline 4\nline 5\n",
			":-",  "‖line 1\nline 2\nline 3\nline 4\nline 5\n"
		}
	},
	{ "Ex Range - Forward Pattern Search (:/pat/)",
		"line 1\nline 2 (TODO)\nli‖ne 3\nline 4 (TODO)\nline 5\n",
		{
			":/TODO/", "line 1\nline 2 (TODO)\nline 3\n‖line 4 (TODO)\nline 5\n"
		}
	},
	{ "Ex Range - Backward Pattern Search (:?pat?)",
		"line 1\nline 2 (TODO)\nline 3\nli‖ne 4 (TODO)\nline 5\n",
		{
			":?TODO?", "line 1\n‖line 2 (TODO)\nline 3\nline 4 (TODO)\nline 5\n"
		}
	},
	{ "Ex Range - Semicolon Separator (:;)",
		"line 1\nli‖ne 2\nline 3\nline 4\nline 5\n",
		{
			":1;+2", "line 1\nline 2\n‖line 3\nline 4\nline 5\n"
		}
	},
	{ "Ex Delete - Current Line (:d)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":d", "line 1\n‖line 3\n"
		}
	},
	{ "Ex Delete - Specific Line (:1d)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":1d", "‖line 2\nline 3\n"
		}
	},
	{ "Ex Delete - Range (:1,2d)",
		"line 1\nline 2\nli‖ne 3\n",
		{
			":1,2d", "‖line 3\n"
		}
	},
	{ "Ex Delete - Whole Document (:%d)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":%d", "‖"
		}
	},
	{ "Ex Delete - To EOF (:.,$d)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":.,$d", "‖line 1\n"
		}
	},
	{ "Ex Substitute - Current Line (:s)",
		"‖foo foo\nbar\n",
		{
			":s/foo/baz/", "‖baz foo\nbar\n"
		}
	},
	{ "Ex Substitute - Global Flag (:s/g)",
		"‖foo foo foo\nbar\n",
		{
			":s/foo/baz/g", "‖baz baz baz\nbar\n"
		}
	},
	{ "Ex Substitute - Range (:1,2s)",
		"apple\napple\n‖apple\n",
		{
			":1,2s/apple/orange/", "orange\n‖orange\napple\n"
		}
	},
	{ "Ex Substitute - Whole Document (:%s)",
		"‖x x\nx x\n",
		{
			":%s/x/y/g", "y y\n‖y y\n"
		}
	},
	{ "Ex Substitute - Whole Match (&)",
		"‖hello world\n",
		{
			":s/world/[&]/", "‖hello [world]\n"
		}
	},
	{ "Ex Substitute - Capture Groups",
		"‖ab cd\n",
		{
			":s/(a)(b)/\\2\\1/", "‖ba cd\n"
		}
	},
	{ "Ex Substitute - No Match",
		"abc\nd‖ef\n",
		{
			":s/zzz/yyy/", "abc\nd‖ef\n"
		}
	},
	{ "Ex Substitute - Alternate Delimiter (#)",
		"‖a/b\n",
		{
			":s#/#_#", "‖a_b\n"
		}
	},
	{ "Ex Global - Delete (:g/pat/d)",
		"‖keep\nTODO a\nkeep2\nTODO b\n",
		{
			":g/TODO/d", "keep\n‖keep2\n"
		}
	},
	{ "Ex Global - Range (:2,3g/pat/d)",
		"‖a x\nb x\nc x\nd x\n",
		{
			":2,3g/x/d", "a x\n‖d x\n"
		}
	},
	{ "Ex Global - Substitute (:g/pat/s)",
		"‖foo a\nbar\nfoo b\n",
		{
			":g/foo/s/foo/baz/", "baz a\nbar\n‖baz b\n"
		}
	},
	{ "Ex Global - No Match",
		"‖abc\ndef\n",
		{
			":g/zzz/d", "‖abc\ndef\n"
		}
	},
	{ "Ex Range - Trailing backslash does not crash (#1449)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":/\\", "line 1\nli‖ne 2\nline 3\n",
			":?a\\", "line 1\nli‖ne 2\nline 3\n"
		}
	},
	{ "Ex Range - Pattern not found aborts command (#1450)",
		"line 1\nli‖ne 2\nline 3\nline 4\nline 5\n",
		{
			":/NO_SUCH_PAT/d", "line 1\nli‖ne 2\nline 3\nline 4\nline 5\n",
			":/NO_SUCH_PAT/+2d", "line 1\nli‖ne 2\nline 3\nline 4\nline 5\n"
		}
	},
	{ "Ex Substitute - Undo via UndoMgr (#1451)",
		"‖hello world\nhello again\n",
		{
			"iX", "‖Xhello world\nhello again\n",
			":%s/hello/goodbye_cruel/", "Xgoodbye_cruel world\n‖goodbye_cruel again\n",
			"u", "‖Xhello world\nhello again\n",
			"u", "‖hello world\nhello again\n"
		}
	},
	{ "Empty document - Motions are safe no-ops",
		"‖",
		{
			"h", "‖", "l", "‖", "j", "‖", "k", "‖",
			"w", "‖", "b", "‖", "e", "‖",
			"0", "‖", "^", "‖", "$", "‖", "G", "‖", "gg", "‖"
		}
	},
	{ "Empty document - Edits and Ex are safe no-ops",
		"‖",
		{
			"x", "‖", "X", "‖", "dd", "‖", "D", "‖", "dw", "‖",
			"J", "‖", "~", "‖", "<<", "‖", "rx", "‖", "u", "‖",
			"p", "‖", "P", "‖", "/a", "‖", ":d", "‖", ":s/a/b/", "‖", ":%s/a/b/g", "‖"
		}
	},
	{ "Repeat till (t/T with ; and ,) - Adjacent target advances",
		"‖a.b.c.d\n",
		{
			"t.", "‖a.b.c.d\n",
			";",  "a.‖b.c.d\n",
			";",  "a.b.‖c.d\n",
			",",  "a.‖b.c.d\n",
			",",  "a.‖b.c.d\n"
		}
	},
	{ "Repeat till backwards (T with ; and ,)",
		"a.b.c.‖d\n",
		{
			"T.", "a.b.c.‖d\n",
			";",  "a.b.‖c.d\n",
			";",  "a.‖b.c.d\n",
			",",  "a.b.‖c.d\n"
		}
	},
	{ "Ex Substitute - Zero-width anchors (^ and $) and empty replacement",
		"‖foo\nbar\n",
		{
			":s/^/pre_/",   "‖pre_foo\nbar\n",
			":s/$/_suf/",   "‖pre_foo_suf\nbar\n",
			":%s/^/  /g",   "  pre_foo_suf\n  ‖bar\n",
			":1s/pre_//g",  "  ‖foo_suf\n  bar\n"
		}
	},
	{ "Ex Global - Undo (:g/pat/s and :g/pat/d)",
		"‖foo 1\nkeep\nfoo 2\n",
		{
			":g/foo/s/foo/bar/", "bar 1\nkeep\n‖bar 2\n",
			"u",                 "‖foo 1\nkeep\nfoo 2\n",
			":g/foo/d",          "‖keep\n",
			"u",                 "foo 1\nkeep\n‖foo 2\n"
		}
	},
	{ "Ex Range - Out-of-bounds line numbers (:0, :999, :1,999d)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			":0",      "‖line 1\nline 2\nline 3\n",
			":999",    "line 1\nline 2\n‖line 3\n",
			":2,999d", "‖line 1\n"
		}
	},
	{ "Ex Global Substitute (:g/pat/s/.../)",
		"‖keep foo\nTODO foo foo\nkeep2 foo\nTODO foo\n",
		{
			":g/TODO/s/foo/bar/g",   "keep foo\nTODO bar bar\nkeep2 foo\n‖TODO bar\n",
			":2,3g/TODO/s/bar/baz/", "keep foo\n‖TODO baz bar\nkeep2 foo\nTODO bar\n",
		}
	},
	{ "Ex Range - Backward search (?pat?, ?pat?d)",
		"alpha 1\nbeta 2\nalpha 3\n‖gamma 4\n",
		{
			":?beta?",   "alpha 1\n‖beta 2\nalpha 3\ngamma 4\n",
			":?alpha?d", "‖beta 2\nalpha 3\ngamma 4\n",
			":?alpha?",  "beta 2\n‖alpha 3\ngamma 4\n",
		}
	},
	// =========================================================================
	//  Keisen mode (gl / gL)
	// =========================================================================
	{ "Keisen mode (gl): draw thin rectangle with hjkl and exit with Esc",
		"‖\n",
		{
			"gll", "─‖→\n",
			"l",   "──‖→\n",
			"j",   "──┐\n    ‖↓",
			"j",   "──┐\n    │\n    ‖↓",
			"h",   "──┐\n    │\n  ‖←┘",
			"h",   "──┐\n    │\n‖←─┘",
			"k",   "──┐\n‖↑  │\n└─┘",
			"k",   "‖┌─┐\n│  │\n└─┘",
			"\x1bl", "┌‖─┐\n│  │\n└─┘",
		}
	},
	{ "Keisen mode (gl): erase with HJKL",
		"‖┌─┐\n│  │\n└─┘\n",
		{
			"glL", "│‖  ┐\n│  │\n└─┘\n",
			"L",   "│  ‖│\n│  │\n└─┘\n",
			"J",   "│    \n│  ‖  \n└─┘\n",
			"J",   "│    \n│    \n└─‖─\n",
			"H",   "│    \n│    \n└‖    \n",
			"H",   "│    \n│    \n‖│    \n",
			"K",   "│    \n‖      \n      \n",
			"K",   "‖      \n      \n      \n",
		}
	},
	{ "Keisen mode (gl): count prefix and undo",
		"‖\n",
		{
			"gl3l", "───‖→\n",
			"u",    "‖\n",
		}
	},
	{ "Keisen mode (gL): thick rectangle and gl/gL switch",
		"‖\n\n",
		{
			"gLl", "━‖→\n\n",
			"j",   "━┓\n  ‖↓\n",
			"h",   "━┓\n‖←┛\n",
			"k",   "‖┏┓\n┗┛\n",
			"<Down><Down>gll", "┏┓\n┗┛\n─‖→",
		}
	},
	{ "Keisen mode (gL): thick rectangle with vertical ┃ and erase",
		"‖\n",
		{
			"gL2l", "━━‖→\n",
			"2j",   "━━┓\n    ┃\n    ‖↓",
			"2h",   "━━┓\n    ┃\n‖←━┛",
			"2k",   "‖┏━┓\n┃  ┃\n┗━┛",
			"J",    "━━┓\n‖    ┃\n┗━┛",
		}
	},
	{ "Keisen mode (gl): overwrite thick lines with thin lines & thin inner divider",
		"‖┏━┓\n┃  ┃\n┗━┛\n",
		{
			"gl2l", "┌─‖┐\n┃  ┃\n┗━┛\n",
			"2j",   "┌─┐\n┃  │\n┗━‖┘\n",
			"2h",   "┌─┐\n┃  │\n‖└─┘\n",
			"2k",   "‖┌─┐\n│  │\n└─┘\n",
		}
	},
	{ "Keisen mode (gl): thin inner divider inside thick outer frame",
		"┏━┓\n‖┃  ┃\n┗━┛\n",
		{
			"gl2l", "┏━┓\n┠─‖┨\n┗━┛\n",
		}
	},
	{ "Keisen mode (gl): Ctrl+Arrow draw, Shift+Arrow erase, plain Arrow move",
		"‖\n\n",
		{
			"gl<C-Right>", "─‖→\n\n",
			"<C-Down>",    "─┐\n  ‖↓\n",
			"<S-Up>",      "─‖─\n    \n",
			"<Left>",      "‖──\n    \n",
			"<S-Right>",   "  ‖  \n    \n",
		}
	},
	{ "Keisen mode (gl): normal commands work and remain in Keisen mode",
		"abc‖def\n",
		{
			"gl0",   "‖abcdef\n",
			"x",     "‖bcdef\n",
			"u",     "‖abcdef\n",
			"l",     "─‖→ef\n",
			"\x1bl", "─→‖ef\n",
		}
	},
	{ "Keisen mode (gl): boundary no-op at top row / col 0",
		"‖\n",
		{
			"glk", "‖\n",
			"h",   "‖\n",
			"K",   "‖\n",
			"H",   "‖\n",
		}
	},
	{ "Keisen mode (gl): draw down at EOF without trailing newline",
		"‖",
		{
			"glj", "│\n‖↓",
		}
	},
	{ "Keisen mode: cross intersections (thin/thick/mixed)",
		"  ‖  \n───\n    \n",
		{
			"gl2j", "  │\n─┼─\n  ‖↓\n",
		}
	},
	{ "Keisen mode (gL): cross intersection thick x thick",
		"  ‖  \n━━━\n    \n",
		{
			"gL2j", "  ┃\n━╋━\n  ‖↓\n",
		}
	},
	{ "Keisen mode: mixed cross (thick horiz x thin vert = ┿, thin horiz x thick vert = ╂)",
		"  ‖  \n━━━\n    \n",
		{
			"gl2j", "  │\n━┿━\n  ‖↓\n",
		}
	},
	{ "Keisen mode: mixed cross (thin horiz x thick vert = ╂)",
		"  ‖  \n───\n    \n",
		{
			"gL2j", "  ┃\n─╂─\n  ‖↓\n",
		}
	},
	{ "Keisen mode (gl): thin vertical divider inside thick outer frame (┯/┷)",
		"┏‖━┓\n┃  ┃\n┗━┛\n",
		{
			"gl2j", "┏┯┓\n┃│┃\n┗‖┷┛\n",
		}
	},
	{ "Keisen mode (gl): partial erase from ┼ (right -> ┤, down -> ┴)",
		"  │\n─‖┼─\n  │\n",
		{
			"glL", "  │\n─┤‖  \n  │\n",
			"u",   "  │\n─‖┼─\n  │\n",
			"J",   "  │\n─┴─\n  ‖  \n",
		}
	},
	{ "Keisen mode (gl): partial erase from mixed ┠/┨ and ┿ preserves thick axis",
		"┏━┓\n‖┠─┨\n┗━┛\n",
		{
			"gl2L", "┏━┓\n┃  ‖┃\n┗━┛\n",
		}
	},
	{ "Keisen mode (gl): partial erase vertical from ┿ preserves thick horizontal",
		"  │\n━‖┿━\n  │\n",
		{
			"glK",            "  ‖  \n━┯━\n  │\n",
			"<Down>0<Right>J", "    \n━━━\n  ‖  \n",
		}
	},
	{ "Keisen mode (gl): odd column, full-width Japanese, and uneven line lengths",
		"a‖\n",
		{
			"glj", "a│\n ‖↓",
		}
	},
	{ "Keisen mode (gl): full-width Japanese column alignment",
		"あ‖\n\n",
		{
			"glj", "あ│\n  ‖↓\n",
		}
	},
	{ "Keisen mode (gl): short upper line into longer lower line",
		"  ‖\nabcdef\n",
		{
			"glj", "  │\nab‖↓ef\n",
		}
	},
	{ "Keisen mode (gL): overwrite thin rectangle with thick lines",
		"‖┌─┐\n│  │\n└─┘\n",
		{
			"gL2l", "┏━‖┓\n│  │\n└─┘\n",
			"2j",   "┏━┓\n│  ┃\n└─‖┛\n",
			"2h",   "┏━┓\n│  ┃\n‖┗━┛\n",
			"2k",   "‖┏━┓\n┃  ┃\n┗━┛\n",
		}
	},
	{ "Keisen mode: mid-draw gl -> gL corner",
		"‖\n",
		{
			"gll", "─‖→\n",
			"gLj", "─┓\n  ‖↓",
		}
	},
	{ "Keisen mode (gl): count erase undo, single-step undo, and Ctrl+R redo in mode",
		"‖┌─┐\n",
		{
			"gl2L", "│  ‖│\n",
			"u",    "‖┌─┐\n",
		}
	},
	{ "Keisen mode (gl): single-step undo granularity and Ctrl+R redo keeps Keisen mode",
		"‖\n",
		{
			"gll",   "─‖→\n",
			"l",     "──‖→\n",
			"u",     "─‖→\n",
			"<C-r>", "──→‖\n",
			"0j",    "┌─→\n‖↓",
		}
	},
	{ "Keisen mode (gl): i -> Esc exits to Normal, count+Esc cancels, l->h round-trip",
		"‖\n",
		{
			"gll", "─‖→\n",
			"h",   "‖──\n",
			"iX",  "‖X──\n",
			"l",   "X‖──\n",
		}
	},
	{ "Keisen mode (gl): count prefix cancelled by Esc returns to Normal",
		"‖abcdef\n",
		{
			"gl3\x1bl", "a‖bcdef\n",
		}
	},
	// ------------------------------------------------------------------
	//	対称性・Markdown固有テスト拡充（Muse 提案 / #0242）
	// ------------------------------------------------------------------
	{ "Delete to first non-blank (d^)",
		"  abc‖def\n",
		{
			"d^", "  ‖def\n",
			"d^", "  ‖def\n",	// 既に最初の非空白文字にいる場合は不変
			"u",  "  ‖abcdef\n"
		}
	},
	{ "Change to EOF (cG)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			"cGNEW", "line 1\nNE‖W\n"
		}
	},
	{ "Change to top of file (cgg)",
		"line 1\nli‖ne 2\nline 3\n",
		{
			"cggTOP", "TO‖P\nline 3\n"
		}
	},
	{ "Change by repeat find (c;)",
		"‖a-b-c-d\n",
		{
			"f-",  "a‖-b-c-d\n",
			"l",   "a-‖b-c-d\n",
			"c;X", "a-‖Xc-d\n",
			"l",   "a-X‖c-d\n",
			"c;Y", "a-X‖Yd\n"
		}
	},
	{ "Yank forward till char (yt)",
		"‖abc:def\n",
		{
			"yt:", "‖abc:def\n",
			"$",   "abc:de‖f\n",
			"p",   "abc:defab‖c\n"
		}
	},
	{ "Open line on Markdown checkbox (- [ ] and - [x])",
		"- [ ] ‖task1\n",
		{
			"otask2", "- [ ] task1\n- [ ] task‖2\n",
			"o",      "- [ ] task1\n- [ ] task2\n‖\n"	// 空のまま抜けると自動挿入された "- [ ] " は消去される
		}
	},
	{ "Open line on indented checked checkbox (  - [x])",
		"  - [x] ‖done\n",
		{
			"onext", "  - [x] done\n  - [ ] nex‖t\n"
		}
	},
	{ "Join Japanese lines (J and 3J)",
		"‖あいう\nえおか\nきくけ\n",
		{
			"J", "あいう‖ えおか\nきくけ\n"
		}
	},
	{ "Join Japanese lines with spaces (3J)",
		"‖日本語  \n  テスト\n末尾\n",
		{
			"3J", "日本語 ‖ テスト 末尾\n"
		}
	},
	{ "Matching full-width parentheses (%) - Nested",
		"‖あ（い（う）え）お\n",
		{
			"%",   "あ（い（う）え‖）お\n",
			"%",   "あ‖（い（う）え）お\n",
			"ll%", "あ（い（う‖）え）お\n",
			"%",   "あ（い‖（う）え）お\n",
		}
	},
	{ "Matching full-width corner brackets (%) - 「」 and 『』",
		"‖「あ『い』う」\n",
		{
			"%",   "「あ『い』う‖」\n",
			"%",   "‖「あ『い』う」\n",
			"ll%", "「あ『い‖』う」\n",
			"%",   "「あ‖『い』う」\n",
		}
	},
	{ "Matching full-width brackets (%) - Various pairs",
		"‖【見出し】〔注〕［角］｛波｝＜山＞〈小〉\n",
		{
			"%",  "【見出し‖】〔注〕［角］｛波｝＜山＞〈小〉\n",
			"l%", "【見出し】〔注‖〕［角］｛波｝＜山＞〈小〉\n",
			"l%", "【見出し】〔注〕［角‖］｛波｝＜山＞〈小〉\n",
			"l%", "【見出し】〔注〕［角］｛波‖｝＜山＞〈小〉\n",
			"l%", "【見出し】〔注〕［角］｛波｝＜山‖＞〈小〉\n",
			"l%", "【見出し】〔注〕［角］｛波｝＜山＞〈小‖〉\n",
		}
	},
	{ "Matching full-width brackets (%) - Multiline and d%",
		"‖「あいう\nえおか」末尾\n",
		{
			"%",  "「あいう\nえおか‖」末尾\n",
			"%",  "‖「あいう\nえおか」末尾\n",
			"d%", "‖末尾\n",
			"u",  "‖「あいう\nえおか」末尾\n",
		}
	},
	{ "Find char full-width (f/F) - Fullwidth ASCII, space & Japanese punctuation",
		"‖あ、い（う）え。１ａ　終\n",
		{
			"f,", "あ‖、い（う）え。１ａ　終\n",
			"f(", "あ、い‖（う）え。１ａ　終\n",
			"f)", "あ、い（う‖）え。１ａ　終\n",
			"f.", "あ、い（う）え‖。１ａ　終\n",
			"f1", "あ、い（う）え。‖１ａ　終\n",
			"fa", "あ、い（う）え。１‖ａ　終\n",
			"f ", "あ、い（う）え。１ａ‖　終\n",
			"F,", "あ‖、い（う）え。１ａ　終\n",
		}
	},
	{ "Find char full-width (f/;/,) - Japanese brackets [ and ]",
		"‖あ「い」う【え】お\n",
		{
			"f[", "あ‖「い」う【え】お\n",
			";",  "あ「い」う‖【え】お\n",
			",",  "あ‖「い」う【え】お\n",
			"f]", "あ「い‖」う【え】お\n",
			";",  "あ「い」う【え‖】お\n",
		}
	},
	{ "Till char full-width (t/T/;/,) and operator (dt)",
		"‖あいう、えおか、きくけ。\n",
		{
			"t,",  "あい‖う、えおか、きくけ。\n",
			";",   "あいう、えお‖か、きくけ。\n",
			"T,",  "あいう、‖えおか、きくけ。\n",
			"dt.", "あいう、‖。\n",
			"u",   "あいう、‖えおか、きくけ。\n",
		}
	},
	{ "Named registers (\"a, \"b) - yank and put",
		"‖line1\nline2\nline3\n",
		{
			"\"ayy",  "‖line1\nline2\nline3\n",
			"j\"byy", "line1\n‖line2\nline3\n",
			"j\"ap",  "line1\nline2\nline3\n‖line1\n",
			"\"bP",   "line1\nline2\nline3\n‖line2\nline1\n",
		}
	},
	{ "Append register (\"A) - linewise",
		"‖first\nsecond\nthird\n",
		{
			"\"ayy",  "‖first\nsecond\nthird\n",
			"j\"Ayy", "first\n‖second\nthird\n",
			"j\"ap",  "first\nsecond\nthird\n‖first\nsecond\n",
		}
	},
	{ "Append register (\"A) - charwise",
		"‖foo bar baz\n",
		{
			"\"ayw",  "‖foo bar baz\n",
			"w\"Ayw", "foo ‖bar baz\n",
			"$\"ap",  "foo bar bazfoo bar‖ \n",
		}
	},
	{ "Yank register (\"0) and delete history (\"1, \"2)",
		"‖alpha\nbeta\ngamma\ndelta\n",
		{
			"yy",    "‖alpha\nbeta\ngamma\ndelta\n",
			"jdd",   "alpha\n‖gamma\ndelta\n",
			"dd",    "alpha\n‖delta\n",
			"\"0p",  "alpha\ndelta\n‖alpha\n",
			"\"2p",  "alpha\ndelta\nalpha\n‖beta\n",
			"\"1p",  "alpha\ndelta\nalpha\nbeta\n‖gamma\n",
		}
	},
	{ "Black hole register (\"_) preserves unnamed register",
		"‖keep\ndrop\nend\n",
		{
			"yy",     "‖keep\ndrop\nend\n",
			"j\"_dd", "keep\n‖end\n",
			"p",      "keep\nend\n‖keep\n",
		}
	},
	{ "Visual named register (\"a) and clipboard register (\"+)",
		"‖hello world\n",
		{
			"vl\"ay", "‖hello world\n",
			"$\"ap",  "hello worldh‖e\n",
			"\"+yy",  "hello worldh‖e\n",
			"\"+p",   "hello worldhe\n‖hello worldhe\n",
		}
	},
	{ "Marks (ma, `a, 'a, ``, '') - set and jump",
		"  abc‖def\n  ghi\n  jkl\n",
		{
			"ma", "  abc‖def\n  ghi\n  jkl\n",
			"G",  "  abcdef\n  ghi\n  ‖jkl\n",
			"'a", "  ‖abcdef\n  ghi\n  jkl\n",
			"''", "  abcdef\n  ghi\n  ‖jkl\n",
			"`a", "  abc‖def\n  ghi\n  jkl\n",
			"``", "  abcdef\n  ghi\n  ‖jkl\n",
		}
	},
	{ "Marks track edits (insert, delete, undo)",
		"line1\n  ab‖cd\nline3\n",
		{
			"ma",   "line1\n  ab‖cd\nline3\n",
			"gg",   "‖line1\n  abcd\nline3\n",
			"Onew", "ne‖w\nline1\n  abcd\nline3\n",
			"`a",   "new\nline1\n  ab‖cd\nline3\n",
			"ggdd", "‖line1\n  abcd\nline3\n",
			"`a",   "line1\n  ab‖cd\nline3\n",
			"u",    "‖new\nline1\n  abcd\nline3\n",
			"`a",   "new\nline1\n  ab‖cd\nline3\n",
		}
	},
	{ "Marks with operator (d'a linewise)",
		"‖line1\nline2\nline3\nline4\n",
		{
			"jjma",  "line1\nline2\n‖line3\nline4\n",
			"ggd'a", "‖line4\n",
			"u",     "‖line1\nline2\nline3\nline4\n",
		}
	},
	{ "Marks with operator (d`a charwise)",
		"ab‖cdefgh\n",
		{
			"llma", "abcd‖efgh\n",
			"0d`a", "‖efgh\n",
		}
	},
	{ "Marks in Ex range (:'a,'bd)",
		"‖line1\nline2\nline3\nline4\n",
		{
			"jma",     "line1\n‖line2\nline3\nline4\n",
			"jmb",     "line1\nline2\n‖line3\nline4\n",
			":'a,'bd", "line1\n‖line4\n",
		}
	},
	{ "Display line motion (gj/gk/g0/g^/g$) - Wrapped ASCII",
		"012‖3456789  abcdefghijXYZ\n",
		{
			"gj",  "0123456789  a‖bcdefghijXYZ\n",
			"g0",  "0123456789‖  abcdefghijXYZ\n",
			"g^",  "0123456789  ‖abcdefghijXYZ\n",
			"g$",  "0123456789  abcdefg‖hijXYZ\n",
			"gj",  "0123456789  abcdefghijXY‖Z\n",
			"2gk", "012345678‖9  abcdefghijXYZ\n",
			"2gj", "0123456789  abcdefghijXY‖Z\n",
		},
		10
	},
	{ "Display line motion (gj/gk/g0/g$) - Wrapped Japanese",
		"あい‖うえおかきくけこさし\n",
		{
			"gj", "あいうえおかき‖くけこさし\n",
			"gj", "あいうえおかきくけこさ‖し\n",
			"gk", "あいうえおかき‖くけこさし\n",
			"g0", "あいうえお‖かきくけこさし\n",
			"g$", "あいうえおかきくけ‖こさし\n",
		},
		10
	},
	{ "Display line motion with operators (dg$/dg0)",
		"012‖3456789abcdefghij\n",
		{
			"dg$", "012‖abcdefghij\n",
			"u",   "012‖3456789abcdefghij\n",
			"gj",  "0123456789abc‖defghij\n",
			"dg0", "0123456789‖defghij\n",
		},
		10
	},
	{ "Join lines without space (gJ / 3gJ) - Japanese & indent preserved",
		"‖あいう\n  えおか\nきくけ\n",
		{
			"gJ",  "あいう‖  えおか\nきくけ\n",
			"u",   "あい‖う\n  えおか\nきくけ\n",
			"3gJ", "あいう‖  えおかきくけ\n",
		}
	},
	{ "Join lines without space (gJ) - Dot repeat and Visual line",
		"‖a\nb\nc\n",
		{
			"gJ", "a‖b\nc\n",
			".",  "ab‖c\n",
		}
	},
	{ "Join lines without space (gJ) - Visual line (VjgJ)",
		"‖foo\n  bar\nbaz\n",
		{
			"VjgJ", "foo‖  bar\nbaz\n",
		}
	},
	{ "Reselect last visual selection (gv)",
		"‖abcdef\n",
		{
			"vll",  "《ab‖c》def\n",
			"\x1b", "ab‖cdef\n",
			"$",    "abcde‖f\n",
			"gv",   "《ab‖c》def\n",
			"d",    "‖def\n",
		}
	},
	{ "Resume insert at last insert position (gi) - Basic and edit-tracking",
		"‖first\nhello\nworld\n",
		{
			"jA!",  "first\nhello‖!\nworld\n",
			"j0",   "first\nhello!\n‖world\n",
			"gi?",  "first\nhello!‖?\nworld\n",
			"ggdd", "‖hello!?\nworld\n",
			"j0",   "hello!?\n‖world\n",
			"gi.",  "hello!?‖.\nworld\n",
		}
	},
	{ "Fold step-by-step (zm / zr)",
		"‖# H1\nbody1\n## H2\nbody2\n### H3\nbody3\n# End\n",
		{
			"zm", "‖# H1\nbody1\n## H2\nbody2\n### H3\n# End\n",
			"zm", "‖# H1\nbody1\n## H2\n# End\n",
			"zm", "‖# H1\n# End\n",
			"zr", "‖# H1\nbody1\n## H2\n# End\n",
			"zr", "‖# H1\nbody1\n## H2\nbody2\n### H3\n# End\n",
			"zr", "‖# H1\nbody1\n## H2\nbody2\n### H3\nbody3\n# End\n",
		}
	},
	{ "Jump foldable lines (zj / zk)",
		"‖# H1\nbody1\n- parent\n  - child\n## H2\nbody2\n",
		{
			"zj",  "# H1\nbody1\n‖- parent\n  - child\n## H2\nbody2\n",
			"zj",  "# H1\nbody1\n- parent\n  - child\n‖## H2\nbody2\n",
			"2zk", "‖# H1\nbody1\n- parent\n  - child\n## H2\nbody2\n",
		}
	},
	{ "Text objects - word (iw / aw)",
		"foo ba‖r baz\n",
		{
			"diw",    "foo ‖ baz\n",
			"u",      "foo ‖bar baz\n",
			"daw",    "foo ‖baz\n",
			"u",      "foo ‖bar baz\n",
			"ciwXYZ", "foo XY‖Z baz\n",
		}
	},
	{ "Text objects - WORD (iW / aW)",
		"aaa b‖b-cc ddd\n",
		{
			"diW", "aaa ‖ ddd\n",
			"u",   "aaa ‖bb-cc ddd\n",
			"daW", "aaa ‖ddd\n",
		}
	},
	{ "Text objects - brackets (ci( / da()",
		"foo(bar‖baz)qux\n",
		{
			"ci(XY", "foo(X‖Y)qux\n",
			"da(",   "foo‖qux\n",
		}
	},
	{ "Text objects - full-width brackets (ci[ / da[ / ci()",
		"あ「い‖う」え（おか）\n",
		{
			"ci[新", "あ「‖新」え（おか）\n",
			"da[",   "あ‖え（おか）\n",
			"ci(変", "あえ（‖変）\n",
		}
	},
	{ "Text objects - quotes (ci\" / da\" / ci`)",
		"say \"he‖llo\" and `code`\n",
		{
			"ci\"hi", "say \"h‖i\" and `code`\n",
			"da\"",   "say ‖ and `code`\n",
			"ci`val", "say  and `va‖l`\n",
		}
	},
	{ "Text objects - paragraph (dip / dap)",
		"p1a\np1‖b\n\np2a\np2b\n",
		{
			"dip", "‖\np2a\np2b\n",
			"u",   "‖p1a\np1b\n\np2a\np2b\n",
			"dap", "‖p2a\np2b\n",
		}
	},
	{ "Text objects - Visual mode (vi()",
		"foo(ab‖c)bar\n",
		{
			"vi(", "foo(《ab‖c》)bar\n",
			"d",   "foo(‖)bar\n",
		}
	},
	{ "Subword edit (du / cu / yu) - snake_case",
		"‖abc_xyz def\n",
		{
			"yu",    "‖abc_xyz def\n",
			"du",    "‖xyz def\n",
			"u",     "‖abc_xyz def\n",
			"cuNEW", "NE‖W_xyz def\n",
			"02du",  "‖ def\n",
		}
	},
	{ "Subword edit (du / cu) - camelCase",
		"‖abcXyz\n",
		{
			"du",    "‖Xyz\n",
			"u",     "‖abcXyz\n",
			"cufoo", "fo‖oXyz\n",
		}
	},
	{ "Subword edit (du) - CapitalCase & Acronym",
		"‖HTMLParserTest\n",
		{
			"du", "‖ParserTest\n",
			"du", "‖Test\n",
			"u",  "‖ParserTest\n",
		}
	},
	{ "Subword edit (2cu / 2du) - count with snake_case",
		"‖a_b_c\n",
		{
			"2cuXY", "X‖Y_c\n",
			"02du",  "‖\n",
		}
	},
	{ "Dot repeat - no-op D / X must not pollute next dot",
		"‖\nabc\n",
		{
			"D",   "‖\nabc\n",
			"j",   "\n‖abc\n",
			"X",   "\n‖abc\n",
			"i!",  "\n‖!abc\n",
			"$.",  "\n!ab‖!c\n",
		}
	},
	{ "Ex :s with newline replacement - reverse loop",
		"‖a,b\nc,d\n",
		{
			":%s/,/\\n/g", "a\nb\n‖c\nd\n",
		}
	},
	{ "Ex :g with abbreviated del",
		"‖foo1\nbar\nfoo2\nbaz\n",
		{
			":g/foo/del", "bar\n‖baz\n",
		}
	},
	{ "Ex :g with newline-inserting :s",
		"‖foo1\nbar\nfoo2\n",
		{
			":g/foo/s/foo/x\\ny/", "x\ny1\nbar\nx\n‖y2\n",
		}
	},
	{ "Indent/Unindent with non-linewise text object (>iw / <iw)",
		"‖abc def\n",
		{
			">iw", "  ‖abc def\n",
			"<iw", "‖abc def\n",
		}
	},
	{ "cW / cw on empty line - no newline eat and enters Insert",
		"‖\n  abc\n",
		{
			"cWhello", "hell‖o\n  abc\n",
		}
	},
	{ "cw on empty line enters Insert",
		"‖\nabc\n",
		{
			"cwhi", "h‖i\nabc\n",
		}
	},
	{ "Last line J preserves trailing newline",
		"aaa\n‖bbb\n",
		{
			"J", "aaa\n‖bbb\n",
		}
	},
	{ "Named register dot repeat count override (\"a3dd then 2.)",
		"‖1\n2\n3\n4\n5\n6\n",
		{
			"\"a3dd", "‖4\n5\n6\n",
			"2.",     "‖6\n",
		}
	},
	{ "VisualBlock (gb) - BOX yank, delete to spaces, shift-left delete, and overwrite put",
		"‖abcd\n1234\nwxyz\n",
		{
			"lgbjly",   "a‖bcd\n1234\nwxyz\n",
			"jj0p",     "abcd\n1234\nw‖bcz\n 23",
			"u",        "abcd\n1234\nw‖xyz\n",
			"gglgbjld", "a‖  d\n1  4\nwxyz\n",
			"u",        "abcd\n1‖234\nwxyz\n",
			"gglgbjl<C-Delete>", "a‖d\n14\nwxyz\n",
			"u",                 "abcd\n1‖234\nwxyz\n",
			"gglgbjl<C-BS>",     "a‖d\n14\nwxyz\n",
			"u",                 "abcd\n1‖234\nwxyz\n",
		}
	},
	{ "VisualBlock (gb) - free cursor past EOL and EOF",
		"‖ab\n12345\n",
		{
			"gb4ljd",            "‖  \n     \n",
			"u",                 "ab\n‖12345\n",
			"gggb2l3j<C-Delete>", "‖\n45\n",
			"u",                 "ab\n‖12345\n",
		}
	},
	{ "VisualBlock (gb) - block insert (I text Esc)",
		"‖aaa\nbbb\nccc\n",
		{
			"gb2jI// ", "‖// aaa\n// bbb\n// ccc\n",
			"u",        "‖aaa\nbbb\nccc\n",
		}
	},
	{ "VisualBlock (gb) - block insert with short line padding",
		"123‖45\nab\n12345\n",
		{
			"gb2jI|", "123‖|45\nab |\n123|45\n",
			"u",      "123‖45\nab\n12345\n",
		}
	},
	{ "VisualBlock (gb) - block append (A text Esc)",
		"‖aaa\nbb\nccc\n",
		{
			"gb2l2jA;", "aaa‖;\nbb ;\nccc;\n",
			"u",        "aa‖a\nbb\nccc\n",
		}
	},
	{ "Keisen mode (gl / gL) - thin and thick draw",
		"‖    \n    \n",
		{
			"gll\x1b", "─‖→\n    \n",
			"u",       "‖    \n    \n",
			"gLl\x1b", "━‖→\n    \n",
		}
	},
	{ "Count before register + operator (2\"ayy)",
		"‖line1\nline2\nline3\n",
		{
			"2\"ayy", "‖line1\nline2\nline3\n",
			"G\"ap",  "line1\nline2\nline3\n‖line1\nline2\n",
		}
	},
	{ "Visual & VisualLine put (p / \"ap)",
		"‖foo bar baz\n",
		{
			"\"aye",   "‖foo bar baz\n",
			"wve\"ap", "foo fo‖o baz\n",
			"wve\"ap", "foo foo fo‖o\n",
			"u",       "foo foo ‖baz\n",
		}
	},
	{ "VisualLine put replaces selected lines",
		"‖aaa\nbbb\nccc\n",
		{
			"\"ayy",   "‖aaa\nbbb\nccc\n",
			"jVj\"ap", "aaa\n‖aaa\n",
			"u",       "aaa\n‖bbb\nccc\n",
		}
	},
	{ "Execute register as Vi commands (@a / @A / 2@a / @@)",
		"‖dw\nhello world\nfoo bar\nbaz qux\n",
		{
			"\"ay$",  "‖dw\nhello world\nfoo bar\nbaz qux\n",
			"j@a",    "dw\n‖world\nfoo bar\nbaz qux\n",
			"j@@",    "dw\nworld\n‖bar\nbaz qux\n",
			"j@A",    "dw\nworld\nbar\n‖qux\n",
			"u",      "dw\nworld\nbar\n‖baz qux\n",
		}
	},
	{ "Execute register macro with count (2@a) and single undo",
		"‖x\nabcdef\n",
		{
			"\"ay$", "‖x\nabcdef\n",
			"j2@a",  "x\n‖cdef\n",
			"u",     "x\n‖abcdef\n",
		}
	},
	// =========================================================================
	//  Regression tests for ViEngine / ViTest fixes (Gemini review)
	// =========================================================================
	{ "Open line (o / O) on BOX syntax []{round} and empty Esc cleanup",
		"[]{round} ‖box1\n",
		{
			"obox2", "[]{round} box1\n[] box‖2\n",
			"o",     "[]{round} box1\n[] box2\n‖\n",
			"kOtop", "[]{round} box1\n[] to‖p\n[] box2\n\n",
		}
	},
	{ "Open line (o / O) on marker-only list line must not erase line",
		"- ‖\n",
		{
			"oitem", "- \n- ite‖m\n",
			"kOpre", "- pr‖e\n- \n- item\n",
		}
	},
	{ "Surrogate pair (emoji) - $, j, k, Visual delete/yank, r, i",
		"a‖😀b😀\nc😀d😀\n",
		{
			"$",   "a😀b‖😀\nc😀d😀\n",
			"j",   "a😀b😀\nc😀d‖😀\n",
			"k",   "a😀b‖😀\nc😀d😀\n",
			"vd",  "a😀‖b\nc😀d😀\n",
			"u",   "a😀b‖😀\nc😀d😀\n",
			"0lvy","a‖😀b😀\nc😀d😀\n",
			"p",   "a😀‖😀b😀\nc😀d😀\n",
			"u",   "a😀‖b😀\nc😀d😀\n",
			"hr🎉","a‖🎉b😀\nc😀d😀\n",
			"i🚀", "a‖🚀🎉b😀\nc😀d😀\n",
		}
	},
	{ "VisualBlock (gb) on wrapped line - I and A",
		"‖abcdefghi\n123456\n",
		{
			"l<Down>gbjI|", "abcdefg‖|hi\n1|23456\n",
			"u",            "abcdefg‖hi\n123456\n",
			"gbjA;",        "abcdefgh‖;i\n12;3456\n",
			"u",            "abcdefgh‖i\n123456\n",
		},
		6
	},
	{ "gi jumps into folded region and unfolds it",
		"‖# Sec\nbody line\n# Sec2\n",
		{
			"jiX", "# Sec\n‖Xbody line\n# Sec2\n",
			"kza", "‖# Sec\n# Sec2\n",
			"giY", "# Sec\nX‖Ybody line\n# Sec2\n",
		}
	},
	{ "Ex :g/pat/d updates delete register",
		"‖foo1\nbar\nfoo2\n",
		{
			":g/foo/d", "‖bar\n",
			"p",        "bar\n‖foo1\nfoo2\n",
		}
	},
	{ "VisualBlock (gb) with ]] heading jump",
		"‖# H1\nbody\n# H2\n",
		{
			"gb]]d", "‖  H1\n ody\n  H2\n",
		}
	},
};

QString removeCursor(const QString &src, int &pos, int &anchor)
{
	QString dst;
	int p = 0;
	pos = 0;
	anchor = -1;
	for( const QChar ch : src ) {
		if( ch == u'‖' ) {
			pos = p;
			if( anchor == pos ) anchor = -1;
		} else if( ch == u'《' ) {
			anchor = p;
		} else if( ch == u'》' ) {
			if( anchor < 0 ) {
				anchor = p - 1;
				if( anchor > 0 && dst[anchor].isLowSurrogate() && dst[anchor - 1].isHighSurrogate() )
					--anchor;
			}
		} else {
			dst += ch;
			++p;
		}
	}
	return dst;
}

QString visiblePlainText(const TextDocument *doc)
{
	const ViewLineMgr &mgr = doc->lineMgr();
	const int nLines = mgr.lineCount();
	QString text;
	bool first = true;
	for( int ln = 0; ln < nLines; ++ln ) {
		if( mgr.isLineHidden(ln) ) continue;
		if( !first ) text += u'\n';
		first = false;
		const auto s = mgr.lineStartPos(ln);
		const auto len = mgr.lineLength(ln);
		for( TextDocument::pos_t i = 0; i < len; ++i )
			text += mgr[s + i];
	}
	return text;
}

int toVisiblePos(const TextDocument *doc, int pos)
{
	const ViewLineMgr &mgr = doc->lineMgr();
	const int nLines = mgr.lineCount();
	int vpos = 0;
	bool first = true;
	for( int ln = 0; ln < nLines; ++ln ) {
		const int s = static_cast<int>(mgr.lineStartPos(ln));
		const int len = static_cast<int>(mgr.lineLength(ln));
		if( !mgr.isLineHidden(ln) ) {
			if( !first ) vpos += 1;
			first = false;
			if( pos <= s + len )
				return vpos + qMax(0, pos - s);
			vpos += len;
		} else if( pos >= s && pos <= s + len ) {
			return vpos;
		}
	}
	return vpos;
}

QString formatActual(TextEdit *edit)
{
	const TextDocument *doc = edit->document();
	QString act = visiblePlainText(doc);
	const ViEngine *vi = edit->viEngine();
	const int rawPos = (vi && (vi->mode() == ViMode::Visual || vi->mode() == ViMode::VisualLine))
		? static_cast<int>(vi->visualCursor())
		: static_cast<int>(edit->textCursor().position());
	const int vpos = qBound(0, toVisiblePos(doc, rawPos), static_cast<int>(act.size()));
	if( vi && vi->mode() == ViMode::Visual ) {
		const int vanchor = qBound(0, toVisiblePos(doc, static_cast<int>(vi->visualAnchor())), static_cast<int>(act.size()));
		const int lo = qMin(vanchor, vpos);
		const int hi = qMax(vanchor, vpos);
		int hiEnd = hi;
		if( hi < act.size() ) {
			hiEnd += (hi + 1 < act.size() && act[hi].isHighSurrogate() && act[hi + 1].isLowSurrogate()) ? 2 : 1;
		}
		act.insert(hiEnd, u'》');
		act.insert(vpos, u'‖');
		act.insert(lo, u'《');
	} else {
		act.insert(vpos, u'‖');
	}
	act.replace(QChar('\n'), QStringLiteral("\\n"));
	return act;
}

void sendViText(TextEdit *edit, const QString &text)
{
	if( text.isEmpty() )
		return;
	const QChar ch = text[0];
	const int key = (text.size() == 1 && ch == QChar('\n'))
		? Qt::Key_Return
		: ((text.size() == 1 && ch.unicode() < 0x80) ? ch.toUpper().unicode() : 0);
	QKeyEvent ev(QEvent::KeyPress, key, Qt::NoModifier, text);
	edit->replayKeyEvent(&ev);
}

void sendEsc(TextEdit *edit)
{
	QKeyEvent ev(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
	edit->replayKeyEvent(&ev);
}

bool trySendSpecialToken(TextEdit *edit, const QString &cmd, qsizetype &i)
{
	if( cmd[i] != QChar('<') )
		return false;
	const qsizetype closePos = cmd.indexOf(QChar('>'), i + 1);
	if( closePos < 0 )
		return false;
	QString tok = cmd.mid(i + 1, closePos - i - 1);
	Qt::KeyboardModifiers mods = Qt::NoModifier;
	while( tok.size() > 2 && tok[1] == QChar('-') ) {
		if( tok[0] == QChar('C') ) mods |= Qt::ControlModifier;
		else if( tok[0] == QChar('S') ) mods |= Qt::ShiftModifier;
		else return false;
		tok = tok.mid(2);
	}
	int key = 0;
	if( tok == QStringLiteral("Left") ) key = Qt::Key_Left;
	else if( tok == QStringLiteral("Right") ) key = Qt::Key_Right;
	else if( tok == QStringLiteral("Up") ) key = Qt::Key_Up;
	else if( tok == QStringLiteral("Down") ) key = Qt::Key_Down;
	else if( tok == QStringLiteral("Delete") ) key = Qt::Key_Delete;
	else if( tok == QStringLiteral("BS") ) key = Qt::Key_Backspace;
	else if( tok == QStringLiteral("r") && mods == Qt::ControlModifier ) key = Qt::Key_R;
	else return false;

	QKeyEvent ev(QEvent::KeyPress, key, mods);
	edit->replayKeyEvent(&ev);
	i = closePos;
	return true;
}
}

void do_test_vi(MainWindow *mw)
{
	if( !mw ) return;

	int totalTested = 0;
	int totalFailed = 0;
	int totalCases = 0;
	int failedCases = 0;
	mw->do_output(QStringLiteral("\nTest vi commands...\n\n"));

	const QMimeData *origClipMd = QApplication::clipboard()->mimeData();
	const bool savedClipHasImage = origClipMd && origClipMd->hasImage();
	const QImage savedClipImage = savedClipHasImage ? QApplication::clipboard()->image() : QImage();
	const QString savedClipboard = (!savedClipHasImage && origClipMd && origClipMd->hasText()) ? origClipMd->text() : QString();
	static const QRegularExpression reSearchCmd(QStringLiteral(R"(^(\d*)([/?])(.*)$)"));

	for( const ViTestCase &tc : kViTestCases ) {
		++totalCases;
		bool caseFailed = false;
		QApplication::clipboard()->clear();
		MarkdownPreview preview;
		TextEdit edit;
		edit.resize(600, 400);
		edit.setMarkdownHighlight(true);
		edit.setViEnabled(true);

		mw->do_output(tc.m_name + QStringLiteral(": "));
		int pos = 0, anchor = -1;
		const QString initText = removeCursor(tc.m_initialText, pos, anchor);
		edit.setPlainText(initText);
		if( tc.m_wrapWidth > 0 )
			edit.document()->lineMgr().setLineWidth(tc.m_wrapWidth);
		preview.setMarkdown(edit.document());
		edit.setTextChangedCallback([&]() {
			preview.setMarkdown(edit.document());
		});
		edit.document()->setModified(false);
		edit.viEngine()->setEnabled(true);
		{
			TextCursor c = edit.textCursor();
			c.setPosition(pos);
			edit.setTextCursor(c);
		}

		if( (tc.m_steps.size() % 2) != 0 ) {
			++totalTested;
			++totalFailed;
			caseFailed = true;
			mw->do_output(QStringLiteral("\n[FAILED #%1] odd number of steps (%2).\n").arg(totalFailed).arg(tc.m_steps.size()));
		}

		for( qsizetype k = 0; !caseFailed && k + 1 < tc.m_steps.size(); k += 2 ) {
			++totalTested;
			mw->do_output(QStringLiteral("."));
			const QString before = formatActual(&edit);
			const QString &cmd = tc.m_steps[k];

			if( edit.viEngine()->mode() == ViMode::Normal ) {
				const QRegularExpressionMatch sm = reSearchCmd.match(cmd);
				if( sm.hasMatch() ) {
					const int cnt = sm.captured(1).isEmpty() ? 1 : qMax(1, sm.captured(1).toInt());
					const bool forward = (sm.captured(2) == QStringLiteral("/"));
					edit.viEngine()->search(&edit, sm.captured(3), forward, cnt);
					goto verify_step;
				}
			}

			for( qsizetype i = 0; i < cmd.size(); ++i ) {
				const QChar ch = cmd[i];
				if( ch == QChar(0x1b) ) {
					sendEsc(&edit);
					continue;
				}
				if( trySendSpecialToken(&edit, cmd, i) )
					continue;
				if( i == 0 && edit.viEngine()->mode() == ViMode::Normal && (ch == QChar(':') || ch == QChar('/') || ch == QChar('?')) ) {
					const QString body = cmd.mid(i + 1);
					if( ch == QChar(':') ) {
						ViEngine::ExCallbacks cb;
						edit.viEngine()->executeExCommand(&edit, body, cb);
					} else {
						edit.viEngine()->search(&edit, body, ch == QChar('/'));
					}
					break;
				}
				QString seq(ch);
				if( ch.isHighSurrogate() && i + 1 < cmd.size() && cmd[i + 1].isLowSurrogate() )
					seq.append(cmd[++i]);
				sendViText(&edit, seq);
				if( edit.viEngine()->mode() == ViMode::Insert ) {
					const QString ins = cmd.mid(i + 1);
					for( qsizetype j = 0; j < ins.size(); ++j ) {
						QString iseq(ins[j]);
						if( ins[j].isHighSurrogate() && j + 1 < ins.size() && ins[j + 1].isLowSurrogate() )
							iseq.append(ins[++j]);
						sendViText(&edit, iseq);
					}
					sendEsc(&edit);
					break;
				}
			}

		verify_step:
			int expPos = 0, expAnchor = -1;
			const QString expText = removeCursor(tc.m_steps[k + 1], expPos, expAnchor);
			QString expDisp = tc.m_steps[k + 1];
			expDisp.replace(QChar('\n'), QStringLiteral("\\n"));
			const QString actDisp = formatActual(&edit);

			const TextDocument *doc = edit.document();
			const int rawPos = (edit.viEngine()->mode() == ViMode::Visual || edit.viEngine()->mode() == ViMode::VisualLine)
				? static_cast<int>(edit.viEngine()->visualCursor())
				: static_cast<int>(edit.textCursor().position());
			const int actPos = toVisiblePos(doc, rawPos);
			const bool textOk = (visiblePlainText(doc) == expText);
			const bool posOk = (actPos == expPos);
			bool anchorOk = true;
			if( expAnchor >= 0 ) {
				anchorOk = (edit.viEngine()->mode() == ViMode::Visual
					&& toVisiblePos(doc, static_cast<int>(edit.viEngine()->visualAnchor())) == expAnchor);
			} else if( edit.viEngine()->mode() == ViMode::Visual ) {
				anchorOk = false;
			}

			if( !textOk || !posOk || !anchorOk ) {
				++totalFailed;
				caseFailed = true;
				const QString reason = !textOk ? QStringLiteral("wrong document text")
					: (!posOk ? QStringLiteral("wrong cursor position") : QStringLiteral("wrong visual anchor"));
				mw->do_output(QStringLiteral("\n[FAILED #%1] %2.\n").arg(totalFailed).arg(reason));
				mw->do_output(QStringLiteral("Before:   '%1'\n").arg(before));
				mw->do_output(QStringLiteral("Commands: '%1'\n").arg(cmd));
				mw->do_output(QStringLiteral("Expected: '%1'\nActual:   '%2'\n").arg(expDisp, actDisp));
				break;
			}
		}
		if( caseFailed )
			++failedCases;
		mw->do_output(QStringLiteral("\n"));
	}

	if( savedClipHasImage )
		QApplication::clipboard()->setImage(savedClipImage);
	else
		QApplication::clipboard()->setText(savedClipboard);

	const int passed = totalTested - totalFailed;
	const double pct = (totalTested > 0) ? (100.0 * passed / totalTested) : 100.0;
	mw->do_output(QStringLiteral("\n=== Vi Test Summary: %1 / %2 steps PASS (%3%), %4 FAILED | Cases: %5 / %6 PASS ===\n")
		.arg(passed).arg(totalTested).arg(QString::number(pct, 'f', 1)).arg(totalFailed)
		.arg(totalCases - failedCases).arg(totalCases));
}
