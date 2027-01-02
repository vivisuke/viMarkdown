#pragma once

#include <QtWidgets/QMainWindow>
#include <QColor>
#include <QIcon>
#include <QPair>
#include <QPointer>
#include "MarkdownPreview.h"
#include "ui_MainWindow.h"

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindowClass; };
QT_END_NAMESPACE

#define	KEY_LANGUAGE	u"language"

enum {
    SystemDefault = 0,  // Localeに従う（OSの設定に依存）
    English,            // 強制的に英語
    Japanese            // 強制的に日本語
};

class QAction;
class QCalendarWidget;
class QComboBox;
class QDate;
class QDockWidget;
class QFileSystemWatcher;
class QLabel;
class QLineEdit;
class QListWidget;
class QPrinter;
class QSplitter;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
class MarkdownPreview;
class MindMapView;
class TextEdit;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    void do_output(const QString& txt);
    bool openFile(const QString &filePath);
    bool runAutomationScript(const QString &scriptPath, const QString &outLogPath = QString());
    void setAutomationMode(bool enabled) { m_automationMode = enabled; }

protected:
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;

private:
    TextEdit *addEditorTab(const QString &title, const QString &filePath = QString());
    void bindTabToWindow(QSplitter *splitter);
    QWidget *detachTabAt(int index, QString &outTitle, QString &outToolTip);
    void attachDetachedTab(QWidget *tab, const QString &title, const QString &toolTip, int insertIndex = -1);
    void onTabDraggedOut(int index, const QPoint &globalPos);
    TextEdit *textEditAt(int index) const;
    TextEdit *diffEditAt(int index) const;
    TextEdit *currentTextEdit() const;
    TextEdit *currentDiffEdit() const;
    TextEdit *activeTextEdit() const;
    TextEdit *lastActiveTextEdit() const;
    MarkdownPreview *currentRichPreview() const;
    MindMapView *currentMindMapView() const;
    void onToggleMindMapMode(bool checked);
    void syncPreviewPaneVisibility(QSplitter *splitter);
    void onFullScreenMindMapMode();
    void bindMindMapEditCallbacks(MindMapView *mm, TextEdit *edit);
    void updateMindMapForTab(QWidget *tab);
    void onToggleDiffMode(bool checked);
    void onDiffWithFile();
    bool diffWithFilePath(const QString &filePath);
    void addToRecentDiffFiles(const QString &fullPath);
    void onAboutToShow_RecentDiffFiles();
    void onDiffWithClipboard();
    void scheduleDiffUpdate(QWidget *tab);
    void recomputeDiffForTab(QWidget *tab);
    void applyDiffHunk(QWidget *tab, bool fromRight, int dispRow);
    void reflectDiffWord(QWidget *tab, bool fromRight, int srcLine, int rangeIdx, bool reverse = false);
    void syncDiffPeerCursor(TextEdit *srcEdit, TextEdit *dstEdit);
    int findTabByFilePath(const QString &cleanPath) const;
    void activateTab(int index);
    bool saveTab(int index, const QString &explicitPath = QString());
    bool saveDiffPeer(int index, const QString &explicitPath = QString());
    bool maybeSaveDiffPeer(int index);
    bool maybeSaveTab(int index);
    void closeTabForce(int index);
    void openViCmdLine(QChar prefix);
    void onViCmdLineTextChanged(const QString &text);
    void onViCmdLineReturn();
    void cancelViIncSearch();
    void showViCmdFileCompleter();
    void updateViCmdFileCompleter(const QString &raw);
    void applyViCmdFileCompletion();
    void hideViCmdFileCompleter();
    void onCurrentTabChanged(int index);
    void setupEncodingCombo();
    void updateEncodingCombo();
    void onEncodingChanged(int ix);
    void onEolChanged(int ix);
    void updateTabTitle(QWidget *tab);
    void onSwitchToAltFile();
    void onSwitchPane();
    void recordJump(QWidget *fromTab, int fromPos, QWidget *toTab, int toPos);
    void navigateJumpHistory(int delta);
    void onJumpBack();
    void onJumpForward();
    void onTabCloseRequested(int index);
    void onNewWindow();
    void onNewTab();
    void onOpen();
    void onSave();
    void onSaveAs();
    void onExportPDF();
    void onExportHTML();
    void onExportODT();
    void onExportTeX();
    void configureDefaultPrinter(QPrinter &printer) const;
    void onPrint();
    void onPrintPreview();
    void onClose();
    void onUndo();
    void onRedo();
    void updateUndoRedoEnabled();
    void onClipboardDataChanged();
    void flushClipboardHistory();
    void onClipboardHistory();
    void onSettings(int initialTab = -1);
    void onReplace();
    bool findAndSelectMatch(const QString &src, bool forward, TextEdit *targetEdit = nullptr);
    void doReplaceNext(const QString &src, const QString &dst, TextEdit *targetEdit = nullptr);
    void doReplaceAll(const QString &src, const QString &dst, TextEdit *targetEdit = nullptr);
    void onGrep();
    void doGrep(const QString &searchText, const QString &dirPath, const QString &filterText, bool subDir, bool clearOutput);
    bool jumpToOutputLine(int blockNumber);
    struct ThemeColors {
        QColor heading;
        QColor emphasis;
        QColor searchMatch;
        QColor controlMark;
        QColor lineNumBg;
        QColor savedLine;
        QColor modifiedLine;
        QColor tableHeader;
        QColor tableZebra1;
        QColor tableZebra2;
        QColor codeBlockBg;
        QColor quoteBg;
        static ThemeColors defaultLight();
        static ThemeColors defaultDark();
    };

    static bool isSystemDarkMode();
    ThemeColors &activeColors() { return isSystemDarkMode() ? m_darkColors : m_lightColors; }
    const ThemeColors &activeColors() const { return isSystemDarkMode() ? m_darkColors : m_lightColors; }
    void applyActiveThemeColors();
    void applyThemeIcons();
    void applyLineSpacing(int percent);
    void applyColors(const QColor &heading, const QColor &emphasis, const QColor &searchMatch, const QColor &controlMark);
    void applyLineNumColors(const QColor &bg, const QColor &saved, const QColor &modified);
    void applyTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2);
    void applyPreviewBlockBgColors(const QColor &codeBg, const QColor &quoteBg);
    void applyHeadingStyle(const MarkdownPreview::HeadingStyle &style);
    void applyEditorFont(const QString &family, int pointSize);
    void applyPreviewFont(const QString &family, int pointSize);
    void applyPreviewLineSpacing(int percent);
    void applyPreviewZoom(int percent);
    void applyPrintHeaderFooter();
    QString currentPrintDocFileName() const;
    void applyOutputFont(const QString &family, int pointSize);
    void applyKeisenState(bool enabled, bool thick, bool syncActiveVi = true);
    void syncKeisenActionsFromVi(bool isKeisen, bool thick);
    void watchFilePath(const QString &cleanPath);
    void unwatchFilePath(const QString &cleanPath);
    void onWatchedFileChanged(const QString &path);
    void checkExternalFileChanges(const QString &onlyPath = QString());
    bool reloadTabFromDisk(int index);
    void addToRecentFiles(const QString &fullPath);
    void onAboutToShow_RecentFiles();
    void onAboutToShow_FavoriteFiles();
    void onAction_AddThisFavorite();
    void onAction_RemoveFavorites();
    QTreeWidgetItem *findOutlineTopItem(QWidget *tabWidget) const;
    void updateOutlineForTab(QWidget *tabWidget);
    void removeOutlineForTab(QWidget *tabWidget);
    void onOutlineItemClicked(QTreeWidgetItem *item, int column);
    void onCalendarPageChanged(int year, int month);
    void openDiaryDate(const QDate &date);
    QString defaultDiaryBaseDir() const;
    void updateDirBar(const QString &dirPath = QString());
    void onDirItemDoubleClicked(QTreeWidgetItem *item, int column);

    void	onAction_Language();
    void	onSlideShow(bool fromCurrent);
    void	onAction_MarkdownCheatSheet();
    void	onAction_ViCheatSheet();
    void	onAction_MindMapCheatSheet();
    void	onAction_UserAuth();
    void	onAction_About();
    void	onBenchmarkPushBack(int sections = 4);
    void	onBenchmarkPushFront(int sections = 4);
    void	onBenchmarkPasteBreakdown(int sections = 400);
    void	onAction_TestDiff();
    void	onAction_TestCursorSync();

    Ui::MainWindowClass *ui;
    QTabWidget *m_tabWidget = nullptr;
    QDockWidget *m_outlineDock = nullptr;
    QTreeWidget *m_outlineTree = nullptr;
    QDockWidget *m_dirDock = nullptr;
    QLabel *m_dirPathLabel = nullptr;
    QComboBox *m_dirFilterCB = nullptr;
    QTreeWidget *m_dirTree = nullptr;
    QString m_currentDirBarPath;
    QDockWidget *m_calendarDock = nullptr;
    QCalendarWidget *m_calendarWidget = nullptr;
    int m_tabNumber = 0;
    int m_lineSpacingPercent = 0;
    ThemeColors m_lightColors;
    ThemeColors m_darkColors;
    QString m_editorFontFamily;
    int m_editorFontSize = 10;
    QString m_previewFontFamily;
    int m_previewFontSize = 10;
    int m_previewLineSpacingPercent = 0;
    int m_previewZoomPercent = 100;
    MarkdownPreview::PrintHeaderFooter m_printHF;
    MarkdownPreview::HeadingStyle m_headingStyle = MarkdownPreview::HeadingStyle::defaults();
    QString m_outputFontFamily = QStringLiteral("Courier New");
    int m_outputFontSize = 10;
    bool m_viKeybind = false;
    bool m_autoSvgCompleter = true;
    int m_printMarginLeftMm = 10;
    int m_printMarginRightMm = 10;
    int m_printMarginTopMm = 10;
    int m_printMarginBottomMm = 10;
    int m_printPageSizeId = -1;
    bool m_printLandscape = false;
    int m_printColumns = 1;
    bool m_justifyBody = true;
    int m_jaEnSpacingDiv = 4;
    bool m_hangingPunctuation = true;
    bool m_lineEndHalfWidth = true;
    bool m_knuthPlassEnabled = true;
    bool m_pageLayoutMode = false;
    QAction *m_actPageLayoutMode = nullptr;
    bool m_keisenMode = false;
    bool m_thickKeisen = false;
    QAction *m_actKeisenMode = nullptr;
    QAction *m_actThinKeisen = nullptr;
    QAction *m_actThickKeisen = nullptr;
    QAction *m_actDiffMode = nullptr;
    QAction *m_actMindMapMode = nullptr;
    QPointer<QWidget> m_fullScreenMindMapWin;
    QPointer<MindMapView> m_fullScreenMindMapView;
    QPointer<QWidget> m_fullScreenMindMapTab;
    QMenu *m_recentDiffMenu = nullptr;
    QTimer *m_diffTimer = nullptr;
    QVector<QPointer<QWidget>> m_pendingDiffTabs;
    QPointer<TextEdit> m_lastFocusedTextEdit;
    QLineEdit *m_cmdLine = nullptr;
    QListWidget *m_cmdFilePopup = nullptr;
    QComboBox *m_encodingCombo = nullptr;
    QComboBox *m_eolCombo = nullptr;
    QComboBox *m_searchCB = nullptr;
    QAction *m_actIgnoreCase = nullptr;
    QAction *m_actRegExp = nullptr;
    bool m_searchIgnoreCase = true;
    bool m_searchRegExp = true;
    bool m_grepSubDir = false;
    bool m_grepClearOutput = true;
    QString m_grepFilter = QStringLiteral("*.md");
    QStringList m_toolbarSearchHist;
    QStringList m_replaceHist;
    QStringList m_grepDirHist;
    QStringList m_clipboardHist;
    QTimer *m_clipboardSaveTimer = nullptr;
    bool m_clipboardHistDirty = false;
    QChar m_cmdPrefix;
    QString m_lastViPendingCmd;
    bool m_incSearchActive = false;
    QPointer<QWidget> m_incSearchEdit;
    int m_incSearchOrigPos = 0;
    int m_incSearchOrigScroll = 0;
    QString m_incSearchOrigHighlight;
    QStringList m_exHist;
    QStringList m_searchHist;
    int m_exHistIdx = -1;
    QString m_lastDir;
    QList<QPointer<QWidget>> m_tabHistory;
    struct JumpEntry {
        QPointer<QWidget> tab;
        int srcPos = 0;
    };
    QVector<JumpEntry> m_jumpHistory;
    int m_jumpHistoryIdx = -1;
    bool m_navigatingJumpHistory = false;
    bool m_loadingFile = false;
    bool m_automationMode = false;
    QFileSystemWatcher *m_fileWatcher = nullptr;
    bool m_checkingExternalChanges = false;
    QList<QPair<QAction *, QIcon>> m_origActionIcons;
};

