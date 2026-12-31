#pragma once

#include "TextDocument.h"
#include "TextCursor.h"

#include <QChar>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

class QKeyEvent;
class TextEdit;

enum class ViMode {
	Normal = 0,
	Insert,
	Visual,
	VisualLine,
	VisualBlock,
	Replace,
	Keisen,
};

class ViEngine
{
public:
	struct Callbacks {
		std::function<void(const QString &)> showStatus;
		std::function<void(QChar)> openCmdLine;	//	':' / '/' / '?'
		std::function<void(bool)> requestQuit;	//	force
		std::function<bool()> requestSave;
		std::function<void(ViMode, bool)> onModeChanged;	//	(mode, keisenThick)
		std::function<void(int, int)> switchTab;			//	(delta, absoluteIndex; >=0 なら絶対指定)
		std::function<void(const QString &)> openFile;		//	gf 用ファイルオープン
		std::function<void(const QString &)> showPendingCmd;	//	ノーマルモード入力中コマンド表示
	};

	ViEngine() = default;

	void setEnabled(bool enabled, TextEdit *edit = nullptr);
	bool isEnabled() const { return m_enabled; }

	ViMode mode() const { return m_mode; }
	bool isKeisenThick() const { return m_keisenThick; }
	void setMode(ViMode m, TextEdit *edit = nullptr);
	void enterInsertFromIme(TextEdit *edit);
	void setKeisenMode(bool enabled, bool thick, TextEdit *edit = nullptr);
	QString modeLabel() const;
	QString pendingCommandText() const;
	struct PendingCmdCandidate {
		QString display;
		QString sendKeys;
	};
	QVector<PendingCmdCandidate> pendingCommandCandidates(bool isDiffMode) const;
	TextDocument::pos_t visualAnchor() const { return m_visualAnchor; }
	TextDocument::pos_t visualCursor() const { return m_visualCursor; }
	int blockCursorVL() const { return m_blockCursorVL; }
	int blockCursorCol() const { return m_blockCursorCol; }

	void setCallbacks(Callbacks cb) { m_cb = std::move(cb); }

	//	キーイベントを処理したら true（TextEdit 側の通常処理をスキップ）
	bool handleKeyPress(TextEdit *edit, QKeyEvent *event);
	void recordImeCommit(const QString &text);

	//	検索（'/' / '?' コマンドライン確定時・'*' / '#' / 'n' / 'N'）
	void setSearchOptions(bool ignoreCase, bool useRegExp) {
		m_searchIgnoreCase = ignoreCase;
		m_searchRegExp = useRegExp;
	}
	bool searchIgnoreCase() const { return m_searchIgnoreCase; }
	bool searchRegExp() const { return m_searchRegExp; }
	bool search(TextEdit *edit, const QString &pattern, bool forward, int count = 1);
	bool previewSearch(TextEdit *edit, const QString &pattern, bool forward, TextDocument::pos_t fromPos);
	bool searchNext(TextEdit *edit, bool sameDir, int count = 1);

	//	ex コマンド実行（':' 以降の文字列）
	struct ExCallbacks {
		std::function<void(const QString &)> showStatus;
		std::function<void(const QString &)> showOutput;
		std::function<bool(const QString &)> saveFile;		//	引数空なら上書き保存
		std::function<bool()> saveAll;						//	全変更タブを保存 (:wqa / :xa)
		std::function<void(bool)> closeTab;					//	force
		std::function<void(bool)> closeAll;					//	force (:qa / :qa!)
		std::function<void(const QString &)> openFile;		//	引数空ならダイアログ
		std::function<void()> newTab;
	};
	void executeExCommand(TextEdit *edit, const QString &cmdLine, const ExCallbacks &cb);

	static QString cheatSheet();

private:
	struct RecordedKey {
		int key = 0;
		Qt::KeyboardModifiers modifiers = Qt::NoModifier;
		QString text;
		bool isImeCommit = false;
	};

	void resetPending();
	void commitLastEdit();
	void discardCurrentCmd();
	void replayDot(TextEdit *edit, int repeatTimes);
	void clampCursorInNormal(TextEdit *edit);
	int effectiveCount() const;
	bool computeMotionTarget(TextEdit *edit, QChar key, bool ctrl, int count,
	                         bool forOperator, QChar opChar,
	                         TextDocument::pos_t &outPos, bool &outLinewise, bool &outInclusive);
	bool applyOperatorRange(TextEdit *edit, QChar op, TextDocument::pos_t p1, TextDocument::pos_t p2,
	                        bool linewise, bool inclusive, QChar reg = QChar());
	void updateVisualSelection(TextEdit *edit);
	void syncBlockCursorFromPos(const TextDocument *doc, TextDocument::pos_t pos);
	bool doPut(TextEdit *edit, bool before, int count, QChar reg = QChar());
	bool executeRegisterMacro(TextEdit *edit, QChar reg, int count);
	void storeRegister(QChar reg, const QString &text, bool linewise, bool isDelete, bool boxwise = false);
	bool resolveRegister(QChar reg, QString &outText, bool &outLinewise, bool *outBoxwise = nullptr) const;
	void notifyMode(TextEdit *edit);

	struct RegisterEntry {
		QString text;
		bool linewise = false;
		bool boxwise = false;
	};

	bool m_enabled = false;
	ViMode m_mode = ViMode::Normal;
	bool m_keisenThick = false;
	int m_repeatCount = 0;
	int m_opCount = 1;
	QChar m_operator;			//	'd', 'c', 'y', '>', '<'
	QChar m_prefix;				//	'g', 'r', 'f', 'F', 't', 'T', 'Z', '"', '@'
	QChar m_register;			//	'"a'〜'"z', '"A'〜'"Z', '"0'〜'"9', '"_', '"+', '"*', '""'
	QChar m_lastMacroReg;		//	直前の '@x' 実行レジスタ（'@@' 用）
	QChar m_lastFindChar;
	QChar m_lastFindCmd;		//	'f', 'F', 't', 'T'
	TextDocument::pos_t m_visualAnchor = 0;
	TextDocument::pos_t m_visualCursor = 0;
	ViMode m_lastVisualMode = ViMode::Normal;
	TextDocument::pos_t m_lastVisualAnchor = -1;
	TextDocument::pos_t m_lastVisualCursor = -1;
	int m_blockAnchorVL = 0;
	int m_blockAnchorCol = 0;
	int m_blockCursorVL = 0;
	int m_blockCursorCol = 0;
	int m_lastBlockAnchorVL = 0;
	int m_lastBlockAnchorCol = 0;
	int m_lastBlockCursorVL = 0;
	int m_lastBlockCursorCol = 0;
	struct BlockInsertTarget {
		int ln = 0;
		int charOff = 0;
		int padSpaces = 0;
	};
	bool m_blockInsertActive = false;
	int m_blockInsertTopLn = 0;
	TextDocument::pos_t m_blockInsertStartPos = 0;
	QVector<BlockInsertTarget> m_blockInsertTargets;
	bool m_autoListPrefixActive = false;
	TextDocument::pos_t m_autoListPrefixStart = 0;
	TextDocument::pos_t m_autoListPrefixEnd = 0;
	bool m_changeUndoOpen = false;
	RegisterEntry m_unnamedReg;			//	""（無名レジスタ）
	RegisterEntry m_yankReg;			//	"0（直前ヤンク専用）
	RegisterEntry m_deleteRegs[9];		//	"1〜"9（削除履歴）
	RegisterEntry m_namedRegs[26];		//	"a〜"z（名前付きレジスタ）
	QString m_lastSearchPat;
	bool m_lastSearchForward = true;
	bool m_searchIgnoreCase = true;
	bool m_searchRegExp = true;
	QVector<RecordedKey> m_curCmdKeys;
	QVector<RecordedKey> m_lastEditKeys;
	QVector<RecordedKey> m_insertSessionKeys;
	int m_insertRepeatCount = 1;
	int m_preferredCol = -1;
	bool m_recordingInsert = false;
	bool m_imeImplicitInsert = false;
	bool m_replayingDot = false;
	int m_macroDepth = 0;
	int m_macroSteps = 0;
	bool m_inGlobalCmd = false;
	Callbacks m_cb;
};
