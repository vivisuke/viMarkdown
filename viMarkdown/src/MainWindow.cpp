#include <vector>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QFileDialog>
#include <QSplitter>
#include <QMessageBox>
#include <QScrollBar>
#include <QSettings>
#include <QTextBlock>
#include <QComboBox>
#include <QClipboard>
#include <QLabel>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QFileSystemWatcher>
#include <QPrinter>
#include <QPrintDialog>
#include <QPointer>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QDesktopServices>
#include <QLineEdit>
#include <QToolButton>
#include <QTextTable>
#include <QShortcut>
#include <QFile>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTextStream>
#include <QGuiApplication>
#include <QInputMethod>
#include <QLocale>
#include <QStandardPaths>
#include <QDirIterator>
#include <QCryptographicHash>
#include "ver.h"
#include "MainWindow.h"
#include "ui_MainWindow.h"
#include "DocWidget.h"
#include "MarkdownEditor.h"
#include "MarkdownPreview.h"
#include "LangDialog.h"
#include "SettingsDialog.h"
#include "ReplaceDialog.h"
#include "GrepDialog.h"
#include "OutputView.h"
#include "SlideShow.h"
#include "CalendarWidget.h"
#include "UserAuthDialog.h"

#ifdef Q_OS_WIN
//#ifdef _WIN32
#include <windows.h>
#endif

using namespace std;

const int N_RECENT_FILES = 10 + 26;
const int N_FAVORITE_FILES = 10 + 26;
const int MAX_DOC_LOC_HIST_SIZE = 100;

const int OPEN_DST_WIDTH = 50;

enum {
	DIARY_NONE = 0,
	DIARY_NORMAL,
	DIARY_UNDONE,
	DIARY_ALLDONE,
};

const QStringView KEY_RECENT_FILES(u"recentFilePaths");
const QStringView KEY_FAVORITE_FILES(u"favoriteFilePaths");
//const QStringView KEY_EDITOR_FONT_SIZE(u"editorFontSize");

uchar blockType(const QTextBlock &block);
void setBlockType(QTextBlock block, uchar type);
void setPhysicalLine(MarkdownEditor*, QTextBlock &block, int ln, uchar flag);
void do_fold(QTextBlock block /*, QTextDocument *doc*/);
void do_unfold(QTextBlock block /*, QTextDocument *doc*/);
bool isDummyLine(MarkdownEditor* editor, const QTextBlock &block);

Global g;
ViStatus gvi;
// キーは「年月（例: "2026-08"）」などの文字列、または「その月の1日のQDate」
//QMap<QString, MonthDiaryMap> g_monthlyCache;


MainWindow::MainWindow(QWidget *parent)
	: QMainWindow(parent)
	, ui(new Ui::MainWindowClass())
{
	load_settings();
	QDir::setCurrent(g.m_defaultDir);
	//##qDebug() << "setCurrent(" << g.m_defaultDir << ")";
	//static bool to_restore_win = true;
	ui->setupUi(this);
	bool isDarkMode = (qApp->palette().color(QPalette::Window).lightness() < 128);
	if( isDarkMode )
		invertActionIcons(ui->menuBar);
	ui->action_ViKeybindings->setChecked(g.m_viKeybindings);
	connect(ui->plainTextEdit, &OutputView::do_open, this, &MainWindow::do_open_pl);
	ui->mainToolBar->setStyleSheet(
	    "QToolButton:checked {"
	    "   background-color: rgba(0, 120, 215, 60);" // 淡い青色（RGBAの最後が透明度 0-255）
	    "   border: 1px solid #0078d7;"              // 少し濃い目の枠線で引き締める
	    "   border-radius: 2px;"                     // 角を少し丸くするとモダンになります
	    "   color: black;"
	    "}"
	    "QToolButton:hover {"
	    "   background-color: rgba(0, 120, 215, 30);" // マウスホバー時も淡く反応させる
	    "}" );
	insertSearchComboBox();
    auto *escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), m_searchCB);
	escShortcut->setContext(Qt::WidgetWithChildrenShortcut);
	connect(escShortcut, &QShortcut::activated, this, [this]() {
	    // Esc 押下時の処理（例：エディタへフォーカスを戻す）
		DocWidget *docWidget = getCurDocWidget();
		if( docWidget != nullptr )
		    docWidget->m_editor->setFocus();
	});
	updateSearchOptions();
	//updateHTMLModeCheck();		//	HTML or Source チェック状態に
	updateThinThickCheck();		//	細・太罫線モード
	ui->action_OutlineBar->setChecked(true);	//	暫定的
	ui->action_CalendarBar->setChecked(true);	//	暫定的
	setWindowTitle(QString("viMarkdown ") + VER_STR); 
	m_watcher = new QFileSystemWatcher(this);			//	外部アプリによる文書変更監視オブジェクト
	setup_statusBar();
	setAcceptDrops(true);		//	ファイルドロップ可
	setup_tabMenu();
	setup_connections();
	qApp->installEventFilter(this);		//	タブ全閉じでも ':' で ex コマンドラインを開けるように
	//connect(QGuiApplication::inputMethod(), &QInputMethod::localeChanged, 
	//        this, &MainWindow::onImeLocaleChanged);
	// 拡大 (自動的に Windows: Ctrl++, Mac: Cmd++)
	QShortcut *shortcutZoomIn = new QShortcut(QKeySequence::ZoomIn, this);
	connect(shortcutZoomIn, &QShortcut::activated, this, [=](){
	    // ここに拡大処理（または関数の呼び出し）
	    zoomIn(); 
	});
	// 縮小 (自動的に Windows: Ctrl+-, Mac: Cmd+-)
	QShortcut *shortcutZoomOut = new QShortcut(QKeySequence::ZoomOut, this);
	connect(shortcutZoomOut, &QShortcut::activated, this, [=](){
	    // ここに縮小処理
	    zoomOut();
	});
    m_blinkTimer = new QTimer(this);	// カーソル点滅用タイマーの設定 (500ms)
    connect(m_blinkTimer, &QTimer::timeout, this, &MainWindow::toggleCursor);
    m_blinkTimer->start(500);
	m_diffTimer = new QTimer(this);
    m_diffTimer->setSingleShot(true); // 1回だけ発火
    connect(m_diffTimer, &QTimer::timeout, this, [this]() {
		DocWidget *docWidget = getCurDocWidget();
		if( docWidget == nullptr || !docWidget->m_diffMode || m_doing_diff ) return;
		//	v0.3 #1390: do_diff() 後の遅延スクロール復元 (v2)。
		//	イベントループを1周回してから保存値をもう一度戻す。
		QPointer<QScrollBar> vbar1 = docWidget->m_editor->verticalScrollBar();
		QPointer<QScrollBar> vbar2 = docWidget->m_diffview->verticalScrollBar();
		const int vscroll1 = docWidget->m_hasSavedDiffScroll ? docWidget->m_savedDiffScroll1 : (vbar1 ? vbar1->value() : 0);
		const int vscroll2 = docWidget->m_hasSavedDiffScroll ? docWidget->m_savedDiffScroll2 : (vbar2 ? vbar2->value() : 0);
		do_diff();
		if( !vbar1.isNull() && !vbar2.isNull() ) {
			QTimer::singleShot(0, this, [vbar1, vbar2, vscroll1, vscroll2]() {
				if( vbar1.isNull() || vbar2.isNull() ) return;
				QSignalBlocker b1(vbar1.data());
				QSignalBlocker b2(vbar2.data());
				vbar1->setValue(qMin(vscroll1, vbar1->maximum()));
				vbar2->setValue(qMin(vscroll2, vbar2->maximum()));
			});
		}
    });
    //
	QSettings settings;
	//m_editorFontSize = settings.value(KEY_EDITOR_FONT_SIZE).toInt();
	restore_win();
	onAction_NewTab();
	onAction_MarkdownCheatSheet();
	QDate today = QDate::currentDate();
	QString calendarStyle = R"(
	    QCalendarWidget QWidget#qt_calendar_navigationbar {
	        background-color: #808080;
	    }
    )";
    ui->calendarWidget->setStyleSheet(calendarStyle);
    ui->calendarWidget->setFirstDayOfWeek((Qt::DayOfWeek)g.m_firstDayOfWeek);
	onCalendarPageChanged(today.year(), today.month());
}
MainWindow::~MainWindow()
{
	delete ui;
}
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG") {
        MSG *msg = static_cast<MSG *>(message);
        if (msg->message == WM_IME_NOTIFY) {
            if (msg->wParam == IMN_SETOPENSTATUS) {
                HIMC hImc = ImmGetContext(msg->hwnd);
                if (hImc) {
                    bool imeOpen = ImmGetOpenStatus(hImc);
                    ImmReleaseContext(msg->hwnd, hImc);
                    if( g.m_viKeybindings && imeOpen && gvi.m_currentMode == ViMode::Normal ) {
                        gvi.m_currentMode = ViMode::Insert;
                        statusBar()->showMessage("-- INSERT --");
                        DocWidget *docWidget = getCurDocWidget();
                        if( docWidget != nullptr )
                            docWidget->m_editor->viewport()->update();
                    }
                }
            }
        }
    }
#endif
    return QWidget::nativeEvent(eventType, message, result);
}
#if 0	//	期待したように動作しない
void MainWindow::onImeLocaleChanged() {
    QLocale locale = QGuiApplication::inputMethod()->locale();
    if (locale.language() == QLocale::Japanese) {
        qDebug() << "locale.language() == QLocale::Japanese";
    }
}
#endif
void MainWindow::setup_statusBar() {
	//	/?: 用ラベル
	m_prefixLabel = new QLabel(this);
    //m_prefixLabel->setFrame(false); // 外枠の線を消してステータスバーに溶け込ませる
    m_prefixLabel->setStyleSheet("background: transparent;"); // 背景を透過（ライト/ダークテーマ追従）
    m_prefixLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    QFont lbldFont = m_prefixLabel->font();
	lbldFont.setPointSize(12);
	m_prefixLabel->setFont(lbldFont);
	//m_prefixLabel->setWidth(16);
	m_prefixLabel->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    m_prefixLabel->hide();
    statusBar()->addWidget(m_prefixLabel);
	//	/?: 用ラインエディット
	m_cmdLine = new QLineEdit(this);
    m_cmdLine->setFrame(false); // 外枠の線を消してステータスバーに溶け込ませる
    m_cmdLine->setStyleSheet("background: transparent;"); // 背景を透過（ライト/ダークテーマ追従）
    m_cmdLine->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    QFont cmdFont = m_cmdLine->font();
	cmdFont.setPointSize(12);
	m_cmdLine->setFont(cmdFont);
    statusBar()->addWidget(m_cmdLine);
    connect(m_cmdLine, &QLineEdit::returnPressed, this, &MainWindow::on_cmdLine_enter);
    QShortcut *escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), m_cmdLine);
	escShortcut->setContext(Qt::WidgetShortcut);
	connect(escShortcut, &QShortcut::activated, this, &MainWindow::on_cmdLine_escape);
    QShortcut *upShortcut = new QShortcut(QKeySequence(Qt::Key_Up), m_cmdLine);
	upShortcut->setContext(Qt::WidgetShortcut);
	connect(upShortcut, &QShortcut::activated, this, &MainWindow::on_cmdLine_up);
    QShortcut *downShortcut = new QShortcut(QKeySequence(Qt::Key_Down), m_cmdLine);
	downShortcut->setContext(Qt::WidgetShortcut);
	connect(downShortcut, &QShortcut::activated, this, &MainWindow::on_cmdLine_down);
    m_cmdLine->hide();
	(m_lcLabel = new QLabel("0:0", this))->setMinimumWidth(50);
	ui->statusBar->addPermanentWidget(m_lcLabel);		//	ステータスバーに QLabel 設置
	//(m_encLabel = new QLabel("", this))->setMinimumWidth(100);
	//ui->statusBar->addPermanentWidget(m_encLabel);		//	ステータスバーに QLabel 設置
	setup_encodingCombo();
}
void MainWindow::invertActionIcons(QMenu *menu) {
	if (!menu) return;
	const QSize menuIconSize(48, 48);
	for (QAction* action : menu->actions()) {
		QIcon oldIcon = action->icon();
	    if (!oldIcon.isNull()) {
	    	QPixmap pixmap = oldIcon.pixmap(menuIconSize);
	        QImage image = pixmap.toImage();
	        for (int y = 0; y < image.height(); ++y) {
	            for (int x = 0; x < image.width(); ++x) {
	                QColor color = image.pixelColor(x, y);
	                if (color.alpha() > 0) {
	                    image.setPixelColor(x, y, QColor(240, 240, 240, color.alpha()));
	                }
	            }
	        }
	        QIcon newIcon(QPixmap::fromImage(image));
	        action->setIcon(newIcon);
	    }
        if (action->menu()) {
            invertActionIcons(action->menu());
        }
    }
}
void MainWindow::invertActionIcons(QMenuBar *menuBar) {
	if( !menuBar ) return;
	for (QAction* topLevelAction : menuBar->actions()) {
		if (topLevelAction->menu()) {
            invertActionIcons(topLevelAction->menu());
        }
	}
}
void MainWindow::load_settings() {
	QSettings settings;
	QString dfltdir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
	if( dfltdir.isEmpty() ) dfltdir = QDir::homePath();
	g.m_defaultDir = settings.value(KEY_DEFAULT_DIR, dfltdir).toString();
	g.m_viKeybindings = settings.value(KEY_VI_KEYBINDINGS, false).toBool();
	g.m_ignoreCase = settings.value(KEY_IGNORE_CASE, true).toBool();
	g.m_regexp = settings.value(KEY_REGEXP, true).toBool();
	g.m_grepSubDir = settings.value(KEY_GREP_SUBDIR, false).toBool();
	g.m_clearOutput = settings.value(KEY_CLEAR_OUTPUT, true).toBool();
	g.m_auto_svg_completer = settings.value(KEY_AUTO_SVG_CMPL, true).toBool();
	g.m_allCompletedStar = settings.value(KEY_ALL_COMPLETED_STAR, true).toBool();
	g.m_numOfLowFire = settings.value(KEY_NUM_LOW_FIRE, 5).toInt();
	g.m_numOfHighFire = settings.value(KEY_NUM_HIGH_FIRE, 10).toInt();
	g.m_editorFontSize = settings.value(KEY_EDITOR_FONT_SIZE, 12).toInt();		//	デフォルト：12pt
	g.m_previewFontSize = settings.value(KEY_PREVIEW_FONT_SIZE, 12).toInt();		//	デフォルト：12pt
	g.m_activeLnColor = settings.value(KEY_ACTIVA_LINE_COLOR, QColor("#ff0000")).value<QColor>();
	g.m_inactiveLnColor = settings.value(KEY_INACTIVA_LINE_COLOR, QColor("#800000")).value<QColor>();
	g.m_headingsColor = settings.value(KEY_HEADINGS_COLOR, QColor("#800000")).value<QColor>();		//	デフォルト：ダークレッド
	g.m_boldItalicColor = settings.value(KEY_BOLD_ITALIC_COLOR, QColor("#FF00FF")).value<QColor>();		//	紫
	g.m_boldColor = settings.value(KEY_BOLD_COLOR, QColor("#00FF00")).value<QColor>();
	g.m_italicColor = settings.value(KEY_ITALIC_COLOR, QColor("#0000FF")).value<QColor>();
	g.m_strikethroughColor = settings.value(KEY_STRIKETHROUGH_COLOR, QColor("#00ffff")).value<QColor>();
	g.m_matchColor = settings.value(KEY_MATCH_COLOR, QColor("#ffff00")).value<QColor>();
	g.m_CSVTextColor = settings.value(KEY_TABLE_TEXT_COLOR, QColor("black")).value<QColor>();
	g.m_CSVHeaderColor = settings.value(KEY_CSV_HEADER_COLOR, QColor("lightblue")).value<QColor>();
	g.m_CSVZebraColor1 = settings.value(KEY_CSV_ZEBRA_COLOR1, QColor("white")).value<QColor>();
	g.m_CSVZebraColor2 = settings.value(KEY_CSV_ZEBRA_COLOR2, QColor("lightyellow")).value<QColor>();
	g.m_quoteColor = settings.value(KEY_QUOTE_COLOR, QColor("#f0f8ff")).value<QColor>();	// 薄い青
	g.m_codeBlockColor = settings.value(KEY_CODE_BLOCK_COLOR, QColor("lightyellow")).value<QColor>();
	g.m_keisenBlockColor = settings.value(KEY_KEISEN_BLOCK_COLOR, QColor("#c0f0c0")).value<QColor>();		//	淡い緑
	g.m_completedColor = settings.value(KEY_COMPLETED_COLOR, QColor("#c0f0c0")).value<QColor>();		//	淡緑
	g.m_pendingColor = settings.value(KEY_PENDING_COLOR, QColor("#f0c0c0")).value<QColor>();		//	淡赤
	g.m_notesOnlyColor = settings.value(KEY_NOTES_ONLY_COLOR, QColor("#c0c0f0")).value<QColor>();		//	淡青
	g.m_firstDayOfWeek = settings.value(KEY_FIRST_DAY_OF_WEEK, 1).toInt();		//	1 for 月曜日
	g.m_userType = settings.value(KEY_USER_TYPE, UT_TRIAL).toInt();
	g.m_authPassword = settings.value(KEY_AUTH_PASSWORD).toString();
	g.m_authPasswordLen = settings.value(KEY_AUTH_PASSWORD_LEN, 0).toInt();
}
void MainWindow::save_settings() {
    QSettings settings;
    settings.setValue(KEY_DEFAULT_DIR, g.m_defaultDir);
    settings.setValue(KEY_VI_KEYBINDINGS, g.m_viKeybindings);
    settings.setValue(KEY_IGNORE_CASE, g.m_ignoreCase);
    settings.setValue(KEY_REGEXP, g.m_regexp);
    settings.setValue(KEY_GREP_SUBDIR, g.m_grepSubDir);
    settings.setValue(KEY_CLEAR_OUTPUT, g.m_clearOutput);
    settings.setValue(KEY_AUTO_SVG_CMPL, g.m_auto_svg_completer);
    settings.setValue(KEY_ALL_COMPLETED_STAR, g.m_allCompletedStar);
    settings.setValue(KEY_NUM_LOW_FIRE, g.m_numOfLowFire);
    settings.setValue(KEY_NUM_HIGH_FIRE, g.m_numOfHighFire);
    settings.setValue(KEY_EDITOR_FONT_SIZE, g.m_editorFontSize);
    settings.setValue(KEY_PREVIEW_FONT_SIZE, g.m_previewFontSize);
    settings.setValue(KEY_ACTIVA_LINE_COLOR, g.m_activeLnColor);
    settings.setValue(KEY_INACTIVA_LINE_COLOR, g.m_inactiveLnColor);
    settings.setValue(KEY_HEADINGS_COLOR, g.m_headingsColor);
    settings.setValue(KEY_BOLD_ITALIC_COLOR, g.m_boldItalicColor);
    settings.setValue(KEY_BOLD_COLOR, g.m_boldColor);
    settings.setValue(KEY_ITALIC_COLOR, g.m_italicColor);
    settings.setValue(KEY_STRIKETHROUGH_COLOR, g.m_strikethroughColor);
    settings.setValue(KEY_MATCH_COLOR, g.m_matchColor);
    settings.setValue(KEY_TABLE_TEXT_COLOR, g.m_CSVTextColor);
    settings.setValue(KEY_CSV_HEADER_COLOR, g.m_CSVHeaderColor);
    settings.setValue(KEY_CSV_ZEBRA_COLOR1, g.m_CSVZebraColor1);
    settings.setValue(KEY_CSV_ZEBRA_COLOR2, g.m_CSVZebraColor2);
    settings.setValue(KEY_QUOTE_COLOR, g.m_quoteColor);
    settings.setValue(KEY_CODE_BLOCK_COLOR, g.m_codeBlockColor);
    settings.setValue(KEY_KEISEN_BLOCK_COLOR, g.m_keisenBlockColor);
    settings.setValue(KEY_COMPLETED_COLOR, g.m_completedColor);
    settings.setValue(KEY_PENDING_COLOR, g.m_pendingColor);
    settings.setValue(KEY_NOTES_ONLY_COLOR, g.m_notesOnlyColor);
    settings.setValue(KEY_FIRST_DAY_OF_WEEK, g.m_firstDayOfWeek);
    settings.setValue(KEY_USER_TYPE, g.m_userType);
    settings.setValue(KEY_AUTH_PASSWORD, g.m_authPassword);
    settings.setValue(KEY_AUTH_PASSWORD_LEN, g.m_authPasswordLen);
}
void MainWindow::insertSearchComboBox() {
	m_searchCB = new QComboBox;
	m_searchCB->setMaxCount(20);			//	履歴最大数
	m_searchCB->setEditable(true);					 // 入力可能にする
	m_searchCB->setMinimumWidth(160);				// 幅を少し広げる
	m_searchCB->setPlaceholderText(tr("search text")); // プレースホルダー表示
	m_searchCB->setFocusPolicy(Qt::ClickFocus); 	//	直接クリックのみでフォーカス取得
	m_searchCB->lineEdit()->setClearButtonEnabled(true);	//	クリアボタン（Ｘ）設置
	auto actions = m_searchCB->lineEdit()->findChildren<QAction*>();
	if (!actions.isEmpty()) {
	    QAction* clearAction = actions.at(0);
	    connect(clearAction, &QAction::triggered, this, [this]() {
			this->onAction_ClearSearchHighlights();
	    });
	}
	ui->mainToolBar->insertWidget(ui->action_IgnoreCase, m_searchCB);
	//connect(m_searchCB, &QComboBox::activated, this, &MainWindow::onSearchCBActivated);
	connect(m_searchCB->lineEdit(), &QLineEdit::returnPressed, this, [this]() {
		QString text = m_searchCB->currentText();
		if (text.isEmpty()) return;
		//##qDebug() << "text = " << text;
		//do_find();
		do_search(text);
	});
	QSettings settings;
	m_searchHist = settings.value("search/history").toStringList();
	m_replaceHist = settings.value("search/replace").toStringList();
    m_searchCB->clear();
    m_searchCB->addItems(m_searchHist);
	m_grepDirHist = settings.value("search/grepDir").toStringList();
#if 0
    //	ついでに最近のファイル・ディレクトリをカレントディレクトリに設定
	QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
	if( !recentFilePaths.isEmpty() ) {
		QFileInfo fi(recentFilePaths.front());
		QDir::setCurrent(fi.path());
		qDebug() << "setCurrent(" << fi.path() << ")";
	}
#endif
#if	defined(Q_OS_WIN) || defined(Q_OS_LINUX)
	//	メニューバーをメインツールバーに統合
	ui->mainToolBar->insertWidget(ui->action_Undo, ui->menuBar);
#endif
}
void MainWindow::setup_tabMenu() {
	QTabBar* tabBar = ui->tabWidget->tabBar();
	tabBar->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(tabBar, &QTabBar::customContextMenuRequested, this, [this, tabBar](const QPoint &pos) {
	    // 4. クリックされた位置にあるタブのインデックスを取得
	    int index = tabBar->tabAt(pos);
	    if (index == -1) return; // タブ以外の場所（隙間など）なら何もしない
	    ui->tabWidget->setCurrentIndex(index);

	    QMenu menu(this);
	    QAction *closeAction = menu.addAction(tr("Close"));
	    QAction *copyPathAction = menu.addAction(tr("Copy Fullpath"));
	    QAction *copyTitleAction = menu.addAction(tr("Copy Title"));
	    QAction *selectedAction = menu.exec(tabBar->mapToGlobal(pos));
	    if (selectedAction == closeAction) {
	        //ui->tabWidget->removeTab(index); 
	        do_close();
	    } else if (selectedAction == copyPathAction) {
	        DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(index);
	        if( docWidget != nullptr ) {
	        	QClipboard *clipboard = QGuiApplication::clipboard();
	        	if( !docWidget->m_fullPath.isEmpty() )
	        		clipboard->setText(docWidget->m_fullPath);
	        	else
	        		clipboard->setText(docWidget->m_title);
	        }
	    } else if (selectedAction == copyTitleAction) {
	        DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(index);
	        if( docWidget != nullptr ) {
	        	QClipboard *clipboard = QGuiApplication::clipboard();
        		clipboard->setText(docWidget->m_title);
	        }
	    }
	});
	QToolButton *plusButton = new QToolButton(this);
	//plusButton->setText("+");
	plusButton->setIcon(QIcon(":/MainWindow/images/add_48.png"));
	plusButton->setCursor(Qt::PointingHandCursor);
	plusButton->setAutoRaise(true); // 背景を透明にし、ホバー時のみ枠を出す（ブラウザ風）
	ui->tabWidget->setCornerWidget(plusButton, Qt::TopLeftCorner);
	connect(plusButton, &QToolButton::clicked, this, [=](){
		    this->onAction_NewTab();
	});
}
void MainWindow::setup_encodingCombo() {
	m_encodingCombo = new QComboBox(this);
    m_encodingCombo->setFrame(false);
    m_encodingCombo->setFocusPolicy(Qt::NoFocus); // エディタからフォーカスを奪わない
    m_encodingCombo->setStyleSheet("QComboBox { background: transparent; padding: 0px 5px; }");
    m_encodingCombo->addItem("UTF-8",				QStringConverter::Utf8*2);
    m_encodingCombo->addItem("UTF-8 with BOM",		QStringConverter::Utf8*2 + 1); // 後でフラグで判定
    m_encodingCombo->addItem("UTF-16 LE",			QStringConverter::Utf16LE*2);
    m_encodingCombo->addItem("UTF-16 LE with BOM",	QStringConverter::Utf16LE*2+1);
    m_encodingCombo->addItem("UTF-16 BE",			QStringConverter::Utf16BE*2);
    m_encodingCombo->addItem("UTF-16 BE with BOM",	QStringConverter::Utf16BE*2+1);
    //m_encodingCombo->addItem("Shift-JIS",      QStringConverter::System); // または明示的に
    // ステータスバーの右端に追加
    statusBar()->addPermanentWidget(m_encodingCombo);
    connect(m_encodingCombo, &QComboBox::activated, this, &MainWindow::onEncodingChanged);
}
void MainWindow::onEncodingChanged(int ix) {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	int data = m_encodingCombo->itemData(ix).toInt();
    docWidget->m_encoding = (QStringConverter::Encoding)(data / 2);
    docWidget->m_withBOM = (data&1) != 0;
#if 1
	QString mess;
	switch( docWidget->m_encoding ) {
	case QStringConverter::Utf16:
	case QStringConverter::Utf16BE:
	case QStringConverter::Utf16LE:
		mess = "UTF-16";
		break;
	default:
		mess = "UTF-8";
		break;
	}
	if( docWidget->m_withBOM )
		mess += " with BOM";
	//##qDebug() << "encoding = " << mess;
#endif
}
void MainWindow::toggleCursor() {
	g.m_cursorVisible = !g.m_cursorVisible;
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
    docWidget->m_editor->viewport()->update(); 
    docWidget->m_preview->viewport()->update(); 
}
void MainWindow::onAction_TodayString_1() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->insertTodayString("yyyy-MM-dd");
}
void MainWindow::onAction_TodayString_2() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->insertTodayString("MM-dd");
}
void MainWindow::onAction_TodayString_3() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->insertTodayString("dd-MMM-yyyy");
}
void MainWindow::onAction_CSV_MarkdownTable() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->convert_CSV_MarkdownTable();
}
void MainWindow::onAction_MarkdownTable_CSV() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->convert_MarkdownTable_CSV();
}
void MainWindow::onAction_NaviBack() {
	if( m_docLocHist.isEmpty() ) return;
	if( m_docLocIX >= m_docLocHist.size() ) m_docLocIX = m_docLocHist.size() - 1;
	if( m_docLocIX < 1 ) return;
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget != nullptr )
		m_docLocHist[m_docLocIX].m_position = docWidget->m_editor->textCursor().position();
	int nextIx = m_docLocIX - 1;
	while( nextIx >= 0 && m_docLocHist[nextIx].m_fullPath.isEmpty()
		&& tabIndexOf(m_docLocHist[nextIx].m_title, "") < 0 ) {
		--nextIx;
	}
	if( nextIx < 0 ) return;
	m_docLocIX = nextIx;
	const DocLocation item = m_docLocHist[m_docLocIX];
	++m_processing;
	do_open(item.m_title, item.m_fullPath, QString());
	if( item.m_position >= 0 ) {
		DocWidget *dw = getCurDocWidget();
		if( dw != nullptr ) {
			dw->setEditorCurPos(item.m_position);
		}
	}
	--m_processing;
	printDocLocHist();
}
void MainWindow::onAction_NaviForward() {
	if( m_docLocHist.isEmpty() ) return;
	if( m_docLocIX < 0 ) m_docLocIX = 0;
	if( m_docLocIX + 1 >= m_docLocHist.size() ) return;
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget != nullptr && m_docLocIX < m_docLocHist.size() )
		m_docLocHist[m_docLocIX].m_position = docWidget->m_editor->textCursor().position();
	int nextIx = m_docLocIX + 1;
	while( nextIx < m_docLocHist.size() && m_docLocHist[nextIx].m_fullPath.isEmpty()
		&& tabIndexOf(m_docLocHist[nextIx].m_title, "") < 0 ) {
		++nextIx;
	}
	if( nextIx >= m_docLocHist.size() ) return;
	m_docLocIX = nextIx;
	const DocLocation item = m_docLocHist[m_docLocIX];
	++m_processing;
	do_open(item.m_title, item.m_fullPath, QString());
	if( item.m_position >= 0 ) {
		DocWidget *dw = getCurDocWidget();
		if( dw != nullptr ) {
			dw->setEditorCurPos(item.m_position);
		}
	}
	--m_processing;
	printDocLocHist();
}
void MainWindow::onAction_Replace() {
	ReplaceDialog dlg(m_searchHist, m_replaceHist, this);
	connect(&dlg, &ReplaceDialog::do_search, this, &MainWindow::do_search);
	connect(&dlg, &ReplaceDialog::do_replace_next, this, &MainWindow::do_replace_next);
	connect(&dlg, &ReplaceDialog::do_replace_all, this, &MainWindow::do_replace_all);
	connect(&dlg, &ReplaceDialog::do_undo, this, &MainWindow::do_undo_replaceDlg);
	connect(&dlg, &ReplaceDialog::do_redo, this, &MainWindow::do_redo_replaceDlg);
	if (dlg.exec() == QDialog::Accepted) {
		updateSearchOptions();
	}
}
bool MainWindow::do_grep(const QString &searchText, const QString &dirPath, bool grepSubDir) {
	if( !QDir(dirPath).exists() ) {
		QString msg = tr("Directory does not exist: %1").arg(dirPath);
		do_output(msg + "\n");
		statusBar()->showMessage(msg, 5000);
		return false;
	}
	QStringList filters;
    filters << "*.md";
    auto ic = g.m_ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive;
    QRegularExpression re;
    if( g.m_regexp ) {
    	auto opt = g.m_ignoreCase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
		re = QRegularExpression(searchText, opt);
		if( !re.isValid() ) {
			QString msg = tr("Invalid regular expression: %1").arg(re.errorString());
			do_output(msg + "\n");
			statusBar()->showMessage(msg, 5000);
			return false;
		}
    }
    do_output(QString(tr("Grepping '%1' in *.md under '%2' ...\n")).arg(searchText).arg(dirPath));
#if 1
    QDirIterator::IteratorFlags flags = QDirIterator::NoIteratorFlags;
    if (grepSubDir) {
        flags |= QDirIterator::Subdirectories;
    }
    // QDirIterator を使ってファイルを取得
    QDirIterator it(dirPath, filters, QDir::Files | QDir::NoDotAndDotDot, flags);
    while (it.hasNext()) {
        it.next();
        QFileInfo fileInfo = it.fileInfo();
		//if( fileInfo.isDir() ) {
        //	continue;
        //}
        QFile file(fileInfo.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        bool fn_printed = false;
        QTextStream in(&file);
        in.setAutoDetectUnicode(true);
        int lineNum = 0;
        while (!in.atEnd()) {
            lineNum++;
            QString line = in.readLine();
            if ((!g.m_regexp && line.contains(searchText, ic)) ||
                (g.m_regexp && re.match(line).hasMatch()))
            {
                if (!fn_printed) {
                    ++m_nGrepFiles;
                    fn_printed = true;
                    do_output("\n\"" + fileInfo.absoluteFilePath() + "\"\n");
                }
                do_output(QString("%1: %2\n").arg(lineNum, 4).arg(line));
                ++m_nMatchLines;
            }
        }
        file.close();
    }
#else
    for (const QFileInfo &fileInfo : fileList) {
        QFile file(fileInfo.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        bool fn_printed = false;
    	QTextStream in(&file);
        int lineNum = 0;
        while (!in.atEnd()) {
            lineNum++;
            QString line = in.readLine();
            if (!g.m_regexp && line.contains(searchText, ic) ||
            	g.m_regexp && re.match(line).hasMatch())
            {
            	if( !fn_printed ) {
            		++m_nGrepFiles;
            		fn_printed = true;
			        do_output("\n\"" + fileInfo.absoluteFilePath() + "\"\n");
            	}
            	do_output(QString("%1: %2\n").arg(lineNum, 4).arg(line));
            	++m_nMatchLines;
            }
        }
        file.close();
    }
#endif
    return true;
}
void MainWindow::onAction_Grep() {
	GrepDialog dlg(m_searchHist, m_grepDirHist, this);
	if (dlg.exec() == QDialog::Accepted) {
		const QString searchText = dlg.searchText();
		const QString dirPath = dlg.dirText();
		//##qDebug() << "searchText = " << dlg.searchText();
		//##qDebug() << "dir = " << dlg.dirText();
		if( !searchText.isEmpty() ) {
			save_settings();
			if( g.m_clearOutput ) onAction_ClearOutput();
			g.m_lastSearchedPat = searchText;
			m_searchHist.push_front(searchText);
			m_searchHist.removeDuplicates();	//	重複削除
			while( m_searchHist.size() > 20 ) m_searchHist.pop_back();
			{
				QSignalBlocker blocker(m_searchCB);
				m_searchCB->clear();
				m_searchCB->addItems(m_searchHist);
				m_searchCB->setCurrentText(searchText);
			}
			m_grepDirHist.push_front(dirPath);
			m_grepDirHist.removeDuplicates();	//	重複削除
			while( m_grepDirHist.size() > 20 ) m_grepDirHist.pop_back();
			m_nMatchLines = m_nGrepFiles = 0;
			if( do_grep(searchText, dirPath, dlg.isGrepSubDir()) ) {
			    do_output(QString(tr("\nGrepped '%1' in *.md under '%2'.\n")).arg(searchText).arg(dirPath));
			    do_output(QString(tr("%1 lines matches in %2 files.")).arg(m_nMatchLines).arg(m_nGrepFiles));

				DocWidget *docWidget = getCurDocWidget();
				if( docWidget != nullptr )
					docWidget->m_editor->highlightSearchText(searchText);
				ui->plainTextEdit->highlightSearchText(searchText);
			}
		}
	}
}
void MainWindow::onAction_Find() {
	m_searchCB->setFocus();
}
void MainWindow::do_replace_next(const QString srcText, const QString dstText) {
	if( srcText.isEmpty() ) return;
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	if( mdEditor->isReadOnly() ) return;
	QTextCursor cursor = mdEditor->textCursor();
	if( cursor.hasSelection() ) {
		QString selected = cursor.selectedText();
		selected.replace(QChar::ParagraphSeparator, u'\n');
		bool matched = false;
		if( g.m_regexp ) {
			QRegularExpression::PatternOptions opts = QRegularExpression::NoPatternOption;
			if( g.m_ignoreCase )
				opts |= QRegularExpression::CaseInsensitiveOption;
			QRegularExpression re(srcText, opts);
			if( re.isValid() ) {
				QRegularExpressionMatch m = re.match(selected);
				matched = m.hasMatch() && m.capturedStart() == 0 && m.capturedLength() == selected.size();
			}
		} else {
			matched = (selected.compare(srcText, g.m_ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive) == 0);
		}
		if( matched ) {
			//cursor.insertText(dstText);
			mdEditor->do_insertText(cursor, dstText);
			mdEditor->setTextCursor(cursor);
			m_replaceHist.push_front(dstText);
			m_replaceHist.removeDuplicates();	//	重複削除
			while( m_replaceHist.size() > 20 ) m_replaceHist.pop_back();
		}
	}
	do_search(srcText, false);
}
void MainWindow::do_replace_all(const QString srcText, const QString dstText) {
	if( srcText.isEmpty() ) return;
	if( !g.m_regexp && !g.m_ignoreCase && srcText == dstText ) return;
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	if( mdEditor->isReadOnly() ) return;
	QTextDocument::FindFlags flags;
	if( !g.m_ignoreCase )
		flags |= QTextDocument::FindCaseSensitively;
	QRegularExpression re;
	if( g.m_regexp ) {
		auto opt = g.m_ignoreCase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
		re = QRegularExpression(srcText, opt);
		if( !re.isValid() ) {
			statusBar()->showMessage(tr("Invalid regular expression: %1").arg(re.errorString()), 5000);
			return;
		}
	}
	QTextDocument *doc = mdEditor->document();
	QTextCursor cursor(doc), cursor2;
	cursor.beginEditBlock();
	bool undoOpened = false;
	int replacedCount = 0;
	for (;;) {
		cursor2 = g.m_regexp ? doc->find(re, cursor, flags) : doc->find(srcText, cursor, flags);
		if( cursor2.isNull() )
			break;
		const bool emptyMatch = (cursor2.anchor() == cursor2.position());
		cursor = cursor2;
		if( !undoOpened ) {
			mdEditor->openUndoBlock();
			undoOpened = true;
		}
		mdEditor->do_insertText(cursor, dstText);
		++replacedCount;
		if( emptyMatch ) {
			if( !cursor.movePosition(QTextCursor::NextCharacter) )
				break;
		}
	}
	if( undoOpened )
		mdEditor->closeUndoBlock();
	cursor.endEditBlock();
	if( replacedCount > 0 ) {
		m_replaceHist.push_front(dstText);
		m_replaceHist.removeDuplicates();	//	重複削除
		while( m_replaceHist.size() > 20 ) m_replaceHist.pop_back();
		mdEditor->setTextCursor(cursor);
		statusBar()->showMessage(tr("%1 occurrence(s) replaced.").arg(replacedCount), 5000);
	} else {
		statusBar()->showMessage(tr("No match found."), 5000);
	}
}
bool MainWindow::do_search(const QString srcText, bool backward) {
	//##qDebug() << "MainWindow::do_search()";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return false;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	QTextCursor cursor = mdEditor->textCursor();
	g.m_matchedPosition = -1;
	bool found = false;
	if( !srcText.isEmpty() ) {
		QTextDocument::FindFlags flags;
		if( backward )
			flags |= QTextDocument::FindBackward;
		if( !g.m_ignoreCase )
			flags |= QTextDocument::FindCaseSensitively;
		QRegularExpression re;
		if( g.m_regexp ) {
			auto opt = g.m_ignoreCase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
			re = QRegularExpression(srcText, opt);
			if( !re.isValid() ) {
				statusBar()->showMessage(tr("Invalid regular expression: %1").arg(re.errorString()), 5000);
				return false;
			}
		}
		auto findOnce = [&]() {
			return g.m_regexp ? mdEditor->find(re, flags) : mdEditor->find(srcText, flags);
		};
		found = findOnce();
		if (!found) {	//	不一致の場合、文書先頭/末尾から検索
			if( !backward )
				mdEditor->moveCursor(QTextCursor::Start);
			else
				mdEditor->moveCursor(QTextCursor::End);
			found = findOnce();
		}
		if (!found) {
			//##qDebug() << "not found";
			mdEditor->setTextCursor(cursor);
		} else {
			cursor = mdEditor->textCursor();
			g.m_matchedPosition = cursor.anchor();
			QTextBlock matchedBlock = cursor.block();
			QTextBlock prevB;
			for( int guard = 0; guard < 64 && !matchedBlock.isVisible(); ++guard ) {
				QTextBlock b = matchedBlock;
				while( (b = b.previous()).isValid() && !b.isVisible() )
					;
				if( !b.isValid() || b == prevB ) break;
				prevB = b;
				do_unfold(b);
				if( b.next().isValid() && !b.next().isVisible() ) break;
			}
		}
	}
	g.m_lastSearchedPat = srcText;
	mdEditor->highlightSearchText(srcText);
	mdEditor->setFocus();
	if( !srcText.isEmpty() ) {
		m_searchHist.push_front(srcText);
		m_searchHist.removeDuplicates();	//	重複削除
		while( m_searchHist.size() > 20 ) m_searchHist.pop_back();
		{
			QSignalBlocker blocker(m_searchCB);
			m_searchCB->clear();
			m_searchCB->addItems(m_searchHist);
			m_searchCB->setCurrentText(srcText);
		}
	}
    return found;
}
bool MainWindow::do_find(bool backward) {
	//const QString srcText = m_lastSearchedPat;
	if( g.m_lastSearchedPat.isEmpty() ) return false;
	return do_search(g.m_lastSearchedPat, backward);
}
#if 0
void MainWindow::onSearchCBActivated() {
	do_find();
}
#endif
void MainWindow::do_undo_replaceDlg() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->do_undo();
}
void MainWindow::do_redo_replaceDlg() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->do_redo();
}
void MainWindow::onAction_ForwardAgain() {
	do_find();
}
void MainWindow::onAction_BackwardAgain() {
	do_find(true);
}
void MainWindow::onAction_FindWord() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	QTextCursor cursor = mdEditor->textCursor();
	if( !cursor.hasSelection() ) {
		//cursor.movePosition(QTextCursor::StartOfWord, QTextCursor::MoveAnchor);
		//cursor.movePosition(QTextCursor::EndOfWord, QTextCursor::KeepAnchor);
		mdEditor->moveToStartOfWord(cursor, false);
		mdEditor->moveToEndOfWord(cursor, /*selection:*/true);		
		mdEditor->setTextCursor(cursor);
	}
	QString pat = cursor.selectedText();
	if( pat.isEmpty() ) return;
	if( g.m_regexp )
		pat = QRegularExpression::escape(pat);
	m_searchCB->setCurrentText(g.m_lastSearchedPat = pat);
	do_find();
}
void MainWindow::onAction_ClearSearchHighlights() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	g.m_lastSearchedPat.clear();
	mdEditor->highlightSearchText(g.m_lastSearchedPat);
}
void MainWindow::setup_connections() {
	connect(ui->tabWidget, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
	connect(ui->menu_RecentFiles, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_RecentFiles);
	connect(ui->menu_FavoriteFiles, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_FavoriteFiles);
	connect(ui->menu_Insert, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_Insert);
	connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &MainWindow::onFileChanged);
	connect(ui->action_Exit, &QAction::triggered, this, &MainWindow::onAction_Exit);
	connect(ui->action_Language, &QAction::triggered, this, &MainWindow::onAction_Language);
	connect(ui->action_Settings, &QAction::triggered, this, &MainWindow::onAction_Settings);
	connect(ui->action_ColorSettings, &QAction::triggered, this, &MainWindow::onAction_ColorSettings);
	connect(ui->action_Help, &QAction::triggered, this, &MainWindow::onAction_Help);
	connect(ui->action_MarkdownCheatSheet, &QAction::triggered, this, &MainWindow::onAction_MarkdownCheatSheet);
	connect(ui->action_ViCheatSheet, &QAction::triggered, this, &MainWindow::onAction_ViCheatSheet);
	//connect(ui->action_Test, &QAction::triggered, this, &MainWindow::onAction_Test);
	connect(ui->action_TestCharFlags, &QAction::triggered, this, &MainWindow::onAction_TestCharFlags);
	connect(ui->action_TestContextAt, &QAction::triggered, this, &MainWindow::onAction_TestContextAt);
	connect(ui->action_TestLineCrsp, &QAction::triggered, this, &MainWindow::onAction_TestLineCrsp);
	connect(ui->action_TestEtoPCurSync, &QAction::triggered, this, &MainWindow::onAction_TestEtoPCurSync);
	connect(ui->action_TestViCommands, &QAction::triggered, this, &MainWindow::onAction_TestViCommands);
	connect(ui->action_TestDiff, &QAction::triggered, this, &MainWindow::onAction_TestDiff);
	connect(ui->action_TestAll, &QAction::triggered, this, &MainWindow::onAction_TestAll);
	connect(ui->action_TestCursorSync, &QAction::triggered, this, &MainWindow::onAction_TestCursorSync);
	connect(ui->action_RunPTS, &QAction::triggered, this, &MainWindow::onAction_RunPTS);
	//connect(ui->action_DumpCharFlags, &QAction::triggered, this, &MainWindow::onAction_DumpCharFlags);
	connect(ui->action_DumpBlockUserData, &QAction::triggered, this, &MainWindow::onAction_DumpBlockUserData);
	connect(ui->action_DumpBlockUserStates, &QAction::triggered, this, &MainWindow::onAction_DumpBlockUserStates);
	connect(ui->action_DumpHeaderBlocks, &QAction::triggered, this, &MainWindow::onAction_DumpHeaderBlocks);
	connect(ui->action_InsertFront, &QAction::triggered, this, &MainWindow::onAction_InsertFront);
	connect(ui->action_InsertBack, &QAction::triggered, this, &MainWindow::onAction_InsertBack);
	connect(ui->action_AddThisFavorite, &QAction::triggered, this, &MainWindow::onAction_AddThisFavorite);
	connect(ui->action_New, &QAction::triggered, this, &MainWindow::onAction_New);
	connect(ui->action_NewTab, &QAction::triggered, this, &MainWindow::onAction_NewTab);
	connect(ui->action_Open, &QAction::triggered, this, &MainWindow::onAction_Open);
	connect(ui->action_Save, &QAction::triggered, this, &MainWindow::onAction_Save);
	connect(ui->action_SaveAs, &QAction::triggered, this, &MainWindow::onAction_SaveAs);
	connect(ui->action_SaveAll, &QAction::triggered, this, &MainWindow::onAction_SaveAll);
	connect(ui->action_AsPDF, &QAction::triggered, this, &MainWindow::onAction_ExportAsPDF);
	connect(ui->action_Close, &QAction::triggered, this, &MainWindow::onAction_Close);
	connect(ui->action_TodaysDiary, &QAction::triggered, this, &MainWindow::onAction_TodaysDiary);
	connect(ui->action_Print, &QAction::triggered, this, &MainWindow::onAction_Print);
	connect(ui->action_List, &QAction::triggered, this, &MainWindow::onAction_List);
	connect(ui->action_NumList, &QAction::triggered, this, &MainWindow::onAction_NumList);
	connect(ui->action_Checkbox, &QAction::triggered, this, &MainWindow::onAction_Checkbox);
	connect(ui->action_Indent, &QAction::triggered, this, &MainWindow::onAction_Indent);
	connect(ui->action_UnIndent, &QAction::triggered, this, &MainWindow::onAction_UnIndent);
	connect(ui->action_Undo, &QAction::triggered, this, &MainWindow::onAction_Undo);
	connect(ui->action_Redo, &QAction::triggered, this, &MainWindow::onAction_Redo);
	//	フォーカスが文書ペインへ移ったとき、Undo/Redo アクションの有効・無効をフォーカス側の状態で再計算する（#1269）
	connect(qApp, &QApplication::focusChanged, this, [this](QWidget *oldWidget, QWidget *nowWidget) {
		if( nowWidget == nullptr ) return;
		DocWidget *docWidget = getCurDocWidget();
		if( docWidget == nullptr ) return;
		for( QWidget *w = nowWidget; w != nullptr; w = w->parentWidget() ) {
			if( w == docWidget->m_editor || w == docWidget->m_preview || w == docWidget->m_diffview ) {
				updateUndoRedoEnabled();
				return;
			}
		}
	});
	connect(ui->action_CopyVisibleText, &QAction::triggered, this, &MainWindow::onAction_CopyVisibleText);
	connect(ui->action_Cut, &QAction::triggered, this, &MainWindow::onAction_Cut);
	connect(ui->action_SelectAll, &QAction::triggered, this, &MainWindow::onAction_SelectAll);
	connect(ui->action_Paste, &QAction::triggered, this, &MainWindow::onAction_Paste);
	connect(ui->action_Heading, &QAction::triggered, this, &MainWindow::onAction_Heading);
	connect(ui->action_Bold, &QAction::triggered, this, &MainWindow::onAction_Bold);
	connect(ui->action_Italic, &QAction::triggered, this, &MainWindow::onAction_Italic);
	connect(ui->action_Strikethrough, &QAction::triggered, this, &MainWindow::onAction_Strikethrough);
	connect(ui->action_Link, &QAction::triggered, this, &MainWindow::onAction_Link);
	connect(ui->action_AlignLeft, &QAction::triggered, this, &MainWindow::onAction_AlignLeft);
	connect(ui->action_AlignCenter, &QAction::triggered, this, &MainWindow::onAction_AlignCenter);
	connect(ui->action_AlignRight, &QAction::triggered, this, &MainWindow::onAction_AlignRight);
	connect(ui->action_TodayString_1, &QAction::triggered, this, &MainWindow::onAction_TodayString_1);
	connect(ui->action_TodayString_2, &QAction::triggered, this, &MainWindow::onAction_TodayString_2);
	connect(ui->action_TodayString_3, &QAction::triggered, this, &MainWindow::onAction_TodayString_3);
	connect(ui->action_CSV_MarkdownTable, &QAction::triggered, this, &MainWindow::onAction_CSV_MarkdownTable);
	connect(ui->action_MarkdownTable_CSV, &QAction::triggered, this, &MainWindow::onAction_MarkdownTable_CSV);
	connect(ui->action_NaviForward, &QAction::triggered, this, &MainWindow::onAction_NaviForward);
	connect(ui->action_NaviBack, &QAction::triggered, this, &MainWindow::onAction_NaviBack);
	connect(ui->action_IgnoreCase, &QAction::toggled, this, &MainWindow::onAction_IgnoreCase);
	connect(ui->action_RegExp, &QAction::toggled, this, &MainWindow::onAction_RegExp);
	connect(ui->action_Find, &QAction::triggered, this, &MainWindow::onAction_Find);
	connect(ui->action_ForwardAgain, &QAction::triggered, this, &MainWindow::onAction_ForwardAgain);
	connect(ui->action_BackwardAgain, &QAction::triggered, this, &MainWindow::onAction_BackwardAgain);
	connect(ui->action_FindWord, &QAction::triggered, this, &MainWindow::onAction_FindWord);
	connect(ui->action_ClearSearchHighlights, &QAction::triggered, this, &MainWindow::onAction_ClearSearchHighlights);
	connect(ui->action_Replace, &QAction::triggered, this, &MainWindow::onAction_Replace);
	connect(ui->action_Grep, &QAction::triggered, this, &MainWindow::onAction_Grep);
	connect(ui->action_DiffMode, &QAction::toggled, this, &MainWindow::onAction_DiffMode);
	connect(ui->action_DiffWithFile, &QAction::triggered, this, &MainWindow::onAction_DiffWithFile);
	connect(ui->action_KeisenMode, &QAction::toggled, this, &MainWindow::onAction_KeisenMode);
	connect(ui->action_ThinKeisen, &QAction::toggled, this, &MainWindow::onAction_ThinKeisen);
	connect(ui->action_ThickKeisen, &QAction::toggled, this, &MainWindow::onAction_ThickKeisen);
	connect(ui->action_OpenPrev, &QAction::triggered, this, &MainWindow::onAction_OpenPrev);
	connect(ui->action_OpenNext, &QAction::triggered, this, &MainWindow::onAction_OpenNext);
	connect(ui->action_HTML, &QAction::toggled, this, &MainWindow::onAction_HTML);
	connect(ui->action_Source, &QAction::toggled, this, &MainWindow::onAction_Source);
	connect(ui->action_OutlineBar, &QAction::toggled, this, &MainWindow::onAction_OutlineBar);
	connect(ui->action_CalendarBar, &QAction::toggled, this, &MainWindow::onAction_CalendarBar);
	connect(ui->action_FoldAll, &QAction::triggered, this, &MainWindow::onAction_FoldAll);
	connect(ui->action_UnfoldAll, &QAction::triggered, this, &MainWindow::onAction_UnfoldAll);
	connect(ui->action_FocusOutline, &QAction::triggered, this, &MainWindow::onAction_FocusOutline);
	connect(ui->action_OutputBar, &QAction::toggled, this, &MainWindow::onAction_OutputBar);
	connect(ui->action_ViKeybindings, &QAction::toggled, this, &MainWindow::onAction_ViKeybindings);
	connect(ui->action_ClearOutput, &QAction::triggered, this, &MainWindow::onAction_ClearOutput);
	connect(ui->action_SlideShow, &QAction::triggered, this, &MainWindow::onAction_SlideShow);
	connect(ui->action_NextTab, &QAction::triggered, this, &MainWindow::onAction_NextTab);
	connect(ui->action_PrevTab, &QAction::triggered, this, &MainWindow::onAction_PrevTab);
	connect(ui->action_ToggleFocus, &QAction::triggered, this, &MainWindow::onAction_ToggleFocus);
	connect(ui->action_SwitchToAltFile, &QAction::triggered, this, &MainWindow::onAction_SwitchToAltFile);
	connect(ui->action_TagJump, &QAction::triggered, this, &MainWindow::onAction_TagJump);
	connect(ui->outlineBar, &QDockWidget::visibilityChanged, this, &MainWindow::onOutlineBarVisibilityChanged);
	connect(ui->calendarBar, &QDockWidget::visibilityChanged, this, &MainWindow::onCalendarBarVisibilityChanged);
	connect(ui->outputBar, &QDockWidget::visibilityChanged, this, &MainWindow::onOutputBarVisibilityChanged);
	//	ドッキングバーの表示/非表示でも diff 領域の大きさが変わるため、リサイズ時と同様に再diffする（v0.3 #1357）
	for (QDockWidget *dock : findChildren<QDockWidget*>()) {
		connect(dock, &QDockWidget::visibilityChanged, this, [this](bool) {
			DocWidget *docWidget = getCurDocWidget();
			if( docWidget != nullptr && docWidget->m_diffMode && !m_doing_diff )
				m_diffTimer->start(500);
		});
	}
	connect(ui->treeWidget, &QTreeWidget::currentItemChanged, this, &MainWindow::onTreeCurrentItemChanged);
	//connect(ui->treeWidget, &QTreeWidget::itemDoubleClicked, this, &MainWindow::onTreeItemDoubleClicked);
	connect(ui->treeWidget, &QTreeWidget::itemActivated, this, &MainWindow::onTreeItemActivated);				//	ダブルクリック or Enter 押下
	connect(ui->action_UserAuth, &QAction::triggered, this, &MainWindow::onAction_UserAuth);
	connect(ui->action_AboutViMarkdown, &QAction::triggered, this, &MainWindow::onAction_About);
	connect(ui->calendarWidget, &QCalendarWidget::currentPageChanged, this, &MainWindow::onCalendarPageChanged);
	connect(ui->calendarWidget, &QCalendarWidget::clicked, this, &MainWindow::onCalendarClicked);
}
void MainWindow::restore_win() {
	QSettings settings;
	settings.beginGroup("MainWindow");
	
	// 保存されていた値があれば復元、なければ何もしない
	const QByteArray geometry = settings.value("geometry").toByteArray();
	if (!geometry.isEmpty()) {
		restoreGeometry(geometry);
	}
	const QByteArray windowState = settings.value("windowState").toByteArray();
	if (!windowState.isEmpty()) {
		restoreState(windowState);
	}
	settings.endGroup();
}
void MainWindow::resizeEvent(QResizeEvent *event)
{
	QMainWindow::resizeEvent(event);
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget != nullptr && docWidget->m_diffMode && !m_doing_diff )
		m_diffTimer->start(500);	//	リサイズ終了後に1回だけ再diffする（v0.3 #1256）
}
void MainWindow::closeEvent(QCloseEvent *event) {
	for(int ix = 0; ix < ui->tabWidget->count(); ++ix) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
		if( !confirmAndSave(docWidget) ) {
			event->ignore();
			return;
		}
	}
	QSettings settings;
	//QStringList history;
    //for (int i = 0; i < m_searchCB->count(); ++i) {
    //    history << m_searchCB->itemText(i);
    //}
    settings.setValue("search/history", m_searchHist);
    settings.setValue("search/replace", m_replaceHist);
    settings.setValue("search/grepDir", m_grepDirHist);
	settings.beginGroup("MainWindow");
	settings.setValue("geometry", saveGeometry()); // 位置・サイズ
	settings.setValue("windowState", saveState()); // ツールバー・ドックの状態
	settings.endGroup();
	save_settings();
	//
	event->accept();
}
void MainWindow::onCurrentTabChanged(int ix) {
	updateUndoRedoEnabled();
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) {
		QSignalBlocker blocker(ui->action_DiffMode);
		ui->action_DiffMode->setChecked(false);
		return;
	}
	const bool recordHistory = (m_processing == 0);
	if( recordHistory )
		appendToDocLoc(docWidget->m_title, docWidget->m_fullPath, docWidget->m_editor->textCursor().position());		//	現在位置をリストに追加
	++m_processing;
	//##qDebug() << "MainWindow::onCurrentTabChanged()";
	{
		QSignalBlocker blocker(ui->action_DiffMode);
		ui->action_DiffMode->setChecked(docWidget->m_diffMode);
	}
	m_altFullPath = m_curFullPath;
	m_altTitle = m_curTitle;
	m_curFullPath = docWidget->m_fullPath;
	m_curTitle = docWidget->m_title;
	gvi.m_vMode = u' ';
	statusBar()->clearMessage();
	docWidget->m_editor->highlightVText(docWidget->m_editor->textCursor());		//	選択解除
	//QString mess = QString("encoding = %1").arg((int)docWidget->m_encoding);
	//QString mess = docWidget->m_encoding.nema();
	if( !docWidget->m_fullPath.isEmpty() ) {
		QFileInfo fi(docWidget->m_fullPath);
		QString dirPath = fi.absolutePath();
	    QDir::setCurrent(dirPath);
		//##qDebug() << "setCurrent(" << dirPath << ")";
	}
#if 1
	{
		QSignalBlocker encBlocker(m_encodingCombo);
		int data = docWidget->m_encoding*2 + (docWidget->m_withBOM ? 1 : 0);
		ix = m_encodingCombo->findData(data);
		if( ix >= 0 ) m_encodingCombo->setCurrentIndex(ix);
	}
#else
	QString mess = "UTF-8";
	switch( docWidget->m_encoding ) {
	case QStringConverter::Utf16:
	case QStringConverter::Utf16BE:
	case QStringConverter::Utf16LE:
		mess = "UTF-16";
		break;
	}
	if( docWidget->m_withBOM )
		mess += " with BOM";
	//statusBar()->showMessage(mess);
	m_encLabel->setText(mess);
#endif
	--m_processing;
}
void MainWindow::removeHistoryEntries(const QString& title, const QString& fullPath, int pos) {
	for(int i = m_docLocHist.size(); --i >= 0; ) {		//	重複削除
		if( m_docLocHist[i].m_fullPath == fullPath &&
				m_docLocHist[i].m_title == title && m_docLocHist[i].m_position == pos )
		{
			m_docLocHist.removeAt(i);
			if( i <= m_docLocIX )
				--m_docLocIX;
		}
	}
	if( m_docLocIX >= m_docLocHist.size() )
		m_docLocIX = m_docLocHist.size() - 1;
}
void MainWindow::appendToDocLoc(const QString& title, const QString& fullPath, int pos) {
	if( m_processing != 0 ) return;
	while( (int)m_docLocHist.size() - 1 > m_docLocIX )
		m_docLocHist.pop_back();
	removeHistoryEntries(title, fullPath, pos);
	m_docLocHist.push_back(DocLocation(title, fullPath, pos));
	while( m_docLocHist.size() > MAX_DOC_LOC_HIST_SIZE )
		m_docLocHist.pop_front();
	m_docLocIX = m_docLocHist.size() - 1;		//	最後要素index
	printDocLocHist();
}
void MainWindow::printDocLocHist() const {
#ifdef	_DEBUG
	for(int i = 0; i < m_docLocHist.size(); ++i) {
		//##qDebug() << i << ": " << m_docLocHist[i].m_title << ", " << m_docLocHist[i].m_fullPath << ", " << m_docLocHist[i].m_position; {
	}
	//##qDebug() << "m_docLocIX = " << m_docLocIX;
#endif
}
void MainWindow::onFileChanged(const QString& fullPath) {
	if( m_reloadingPaths.contains(fullPath) ) return;
	m_reloadingPaths.append(fullPath);
	struct ReloadGuard {
		QStringList &list;
		QString path;
		~ReloadGuard() { list.removeAll(path); }
	} reloadGuard{m_reloadingPaths, fullPath};

	//	VSCode / Vim 等の削除→リネーム保存で watcher から外れた場合に再登録する
	if( QFileInfo::exists(fullPath) && !m_watcher->files().contains(fullPath) )
		m_watcher->addPath(fullPath);

	int tix = tabIndexOf("", fullPath);
	if( tix < 0 ) return;
	QPointer<DocWidget> docWidget(static_cast<DocWidget*>(ui->tabWidget->widget(tix)));
	if( docWidget.isNull() || docWidget->m_saving ) return;

	QFileInfo fi(fullPath);
	if( !fi.exists() ) {
		statusBar()->showMessage(tr("File was removed or temporarily unavailable: %1").arg(fullPath), 5000);
		return;
	}
	if( docWidget->m_lastFileSize >= 0
		&& fi.lastModified() == docWidget->m_lastFileMtime
		&& fi.size() == docWidget->m_lastFileSize ) {
		return;		//	自己保存または内容変化なし
	}

	statusBar()->showMessage("file changed: " + fullPath, 3000);
	if( docWidget->isModified() ) {
		QMessageBox msgBox(this);
		msgBox.setWindowTitle(tr("External Change Detected"));
		msgBox.setText(tr("The file for the unsaved document has been modified externally."));
		msgBox.setInformativeText(tr("Do you want to reload it?"));

		// ボタンの設定 (Yes, No を配置。誤操作で未保存変更を捨てないよう既定は No)
		msgBox.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
		msgBox.setDefaultButton(QMessageBox::No);

		int ret = msgBox.exec();
		if( docWidget.isNull() ) return;
		if( ret == QMessageBox::No ) {
			fi.refresh();
			if( fi.exists() ) {
				docWidget->m_lastFileMtime = fi.lastModified();
				docWidget->m_lastFileSize = fi.size();
			}
			return;
		}
	}
	if( docWidget.isNull() ) return;
	do_load(fullPath);
}
#if 0
void MainWindow::updateHTMLModeCheck() {
	ui->action_HTML->setChecked(m_htmlMode);
	ui->action_Source->setChecked(!m_htmlMode);
}
#endif
DocWidget *MainWindow::newTabWidget(const QString& title, const QString& fullPath, bool readOnly) {
	auto *docWidget = new DocWidget(this, title, fullPath);
	QFileInfo fi(fullPath);
	if( fullPath.isEmpty() || fi.suffix().toLower() == "md" || fi.suffix().toLower() == "markdown" )
		docWidget->m_docType = DocType::Markdown;
	else
		docWidget->m_docType = DocType::Plain;
	//auto containerWidget = new QWidget;
	//docWidget->setStyleSheet("font-size: 12pt; line-height: 200%;");
	QSplitter *splitter = new QSplitter(Qt::Horizontal, docWidget);
	MarkdownEditor *editor = newEditor(docWidget, splitter, readOnly);
	MarkdownPreview *preview = newPreview(docWidget, splitter, readOnly);
#if INCREMENTAL_UPDATE
	connect(editor->document(), &QTextDocument::contentsChange, docWidget, &DocWidget::onEditorContentsChange);
#endif
	MiniMap *minimap = docWidget->m_minimap = new MiniMap(splitter);
	minimap->m_docWidget = docWidget;
	minimap->setFixedWidth(MINMAP_WIDTH);
	//connect(minimap, &MiniMap::vScrollValueChanged, docWidget, &DocWidget::syncEditorWithMinimap);
	//docWidget->m_mmPixmap = new QPixmap(MINMAP_WIDTH, 100);
	DiffView *diffview = docWidget->m_diffview = new DiffView(this, docWidget, splitter);
	connect(diffview, &MarkdownEditor::do_viCmd, this, &MainWindow::do_viCmd);
	connect(diffview, &MarkdownEditor::changeFontSize, this, &MainWindow::onChangeEditorFontSize);
	connect(diffview->document(), &QTextDocument::modificationChanged, this, &MainWindow::onDiffPeerModificationChanged);
	QTextBlock block = diffview->document()->begin();
	setPhysicalLine(diffview, block, 1, 0);
	diffview->setDiffMode(true);
	//diffview->setLineWrapMode(QPlainTextEdit::NoWrap);
	connect(diffview, &MarkdownEditor::textChanged, this, &MainWindow::onDiffViewChanged);
	connect(diffview, &MarkdownEditor::canUndoRedoChanged, this, &MainWindow::updateUndoRedoEnabled);
	//connect(diffview, &MarkdownEditor::resized, this, &MainWindow::onDiffViewChanged);
	splitter->addWidget(editor);
	splitter->addWidget(preview);
	splitter->addWidget(minimap);
	splitter->addWidget(diffview);
	splitter->setSizes(QList<int>() << 500 << 500 << MINMAP_WIDTH << 500);
	//QSplitterHandle *handle = splitter->handle(2);
	//handle->setEnabled(false);
	QWidget *headerWidget = docWidget->m_headerWidget = new QFrame(docWidget);
	headerWidget->setFixedHeight(24); // 高さを固定
	headerWidget->setObjectName("HeaderWidget");
	headerWidget->setStyleSheet(
		"#HeaderWidget {"
		"   background-color: #f7f7f7;"          // 少し明るめのグレー
		"   border-bottom: 1px solid #d5d5d5;"   // 下側だけの境界線
		"}");
	auto* headerLayout = new QHBoxLayout(headerWidget);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    //QFileInfo fi(fullPath);
	auto* titleLabel = docWidget->m_titleLabel = new QLabel(fi.fileName(), headerWidget);
    titleLabel->setStyleSheet("font-weight: bold; color: #333;");
	docWidget->m_diffviewLabel = new QLabel("", headerWidget);
    docWidget->m_diffviewLabel->setStyleSheet("font-weight: bold; color: #333;");
    QWidget *dummySpacer = new QWidget(headerWidget);
	dummySpacer->setFixedWidth(MINMAP_WIDTH+OPEN_DST_WIDTH);
	QPushButton *pb = new QPushButton("Open...", headerWidget);
	pb->setFixedWidth(OPEN_DST_WIDTH);
	connect(pb, &QAbstractButton::clicked, this, &MainWindow::diffview_open);
    headerLayout->addWidget(titleLabel);
    headerLayout->addWidget(dummySpacer);
    headerLayout->addWidget(docWidget->m_diffviewLabel);
    headerLayout->addWidget(pb);
    //headerLayout->addStretch();
    //
	QVBoxLayout *layout = new QVBoxLayout(docWidget);
	layout->addWidget(headerWidget);
	layout->addWidget(splitter);
	layout->setContentsMargins(0, 0, 0, 0); // 余白をなくして端まで広げる
	layout->setSpacing(0); 

	docWidget->updatePanes();
	//if( docWidget->m_docType != DocType::Markdown )
	//	docWidget->m_preview->hide();
	if( docWidget->m_docType == DocType::Plain )
		editor->setHighlightMarkdown(false);

	docWidget->setModified(false);
	diffview->document()->setModified(false);
	editor->document()->setUndoRedoEnabled(false);
	diffview->document()->setUndoRedoEnabled(false);
	preview->document()->setUndoRedoEnabled(false);
	return docWidget;
}
MarkdownEditor *MainWindow::newEditor(DocWidget *docWidget, QSplitter *splitter, bool readOnly) {
	MarkdownEditor *mdEditor = docWidget->m_editor = new MarkdownEditor(this, docWidget, splitter);
	mdEditor->setReadOnly(readOnly);
	QFont font = mdEditor->font();
	font.setPointSize(g.m_editorFontSize);
	mdEditor->setFont(font);
	mdEditor->setUndoRedoEnabled(true);		//	Undo/Redo 有効
	connect(mdEditor, &MarkdownEditor::cursorPositionChanged, this, &MainWindow::onMdEditCurPosChanged);
	connect(mdEditor, &MarkdownEditor::tab_pressed, this, &MainWindow::onMdEditTabPressed);
	connect(mdEditor, &MarkdownEditor::esc_pressed, this, &MainWindow::onMdEditEscPressed);
	connect(mdEditor, &MarkdownEditor::link_clicked, this, &MainWindow::do_open);
	connect(mdEditor, &MarkdownEditor::do_viCmd, this, &MainWindow::do_viCmd);
	connect(mdEditor, &MarkdownEditor::changeFontSize, this, &MainWindow::onChangeEditorFontSize);
	connect(mdEditor, &MarkdownEditor::posContextChanged, this, &MainWindow::onSrcPosContextChanged);
	connect(mdEditor, &MarkdownEditor::textChanged, this, &MainWindow::onMDTextChanged);
	//connect(mdEditor, &MarkdownEditor::resized, this, &MainWindow::onDiffViewChanged);
	connect(mdEditor, &MarkdownEditor::canUndoRedoChanged, this, &MainWindow::updateUndoRedoEnabled);
	//connect(mdEditor, &MarkdownPreview::textChanged, this, &MainWindow::onMDTextChanged);
	connect(mdEditor->document(), &QTextDocument::modificationChanged, this, &MainWindow::onModificationChanged);
	mdEditor->setPlaceholderText(g.m_japanese ? R"(
ここにMarkdownを入力
マークダウン書式は Output を見てね
)" : R"(
Enter your Markdown here
See Output for Markdown formatting...
)" );
	return mdEditor;
}
MarkdownPreview *MainWindow::newPreview(DocWidget *docWidget, QSplitter *splitter, bool readOnly) {
	MarkdownPreview *preview = docWidget->m_preview = new MarkdownPreview(this, docWidget, splitter, readOnly);
	preview->setMouseTracking(true); // マウスの動きを常に追跡
	preview->setPlaceholderText(g.m_japanese ?
										"プレビュー画面　ここで簡単な編集もできるよ\n" :
										"Preview: Simple editing is supported here.\n");
	//preview->setStyleSheet("font-size: 12pt;");
	//##preview->setStyleSheet("font-size: 12pt; line-height: 2.0;");
	QFont prvFont = preview->font();
	prvFont.setPointSize(g.m_previewFontSize);
	preview->setFont(prvFont);
	if (preview->document())
	    preview->document()->setDefaultFont(prvFont);
	connect(preview, &MarkdownPreview::checkboxLineClicked, this, &MainWindow::onMarkdownPreviewLineClicked);
	connect(preview, &MarkdownPreview::anchorClicked, this, &MainWindow::do_open);
	connect(preview, &MarkdownPreview::textInserted, this, &MainWindow::onTextInsertedAtPreview);
	connect(preview, &MarkdownPreview::textRemoved, this, &MainWindow::onTextRemovedAtPreview);
	connect(preview, &MarkdownPreview::Enter_pressed, this, &MainWindow::onEnter_pressed);
	connect(preview, &MarkdownPreview::Tab_pressed, this, &MainWindow::onTab_pressed);
	connect(preview, &MarkdownPreview::BS_pressed, this, &MainWindow::onBS_pressed);
	connect(preview, &MarkdownPreview::Del_pressed, this, &MainWindow::onDel_pressed);
	connect(preview, &MarkdownPreview::cut_triggered, this, &MainWindow::onCutTriggered);
	connect(preview, &MarkdownPreview::undo_triggered, this, &MainWindow::onUndoTriggered);
	connect(preview, &MarkdownPreview::redo_triggered, this, &MainWindow::onRedoTriggered);
	connect(preview, &MarkdownPreview::fontSizeChanged, this, &MainWindow::onChangePreviewFontSize);
	//connect(preview, &MarkdownPreview::cursorPositionChanged, this, &MainWindow::onPreviewCurPosChanged);
	connect(preview, &MarkdownPreview::posContextChanged, this, &MainWindow::onPrvPosContextChanged);
	connect(preview, &MarkdownPreview::do_output, this, &MainWindow::do_output);
	connect(preview, &MarkdownPreview::do_viCmd, this, &MainWindow::do_viCmd);

	return preview;
}
#if 0
void MainWindow::syncPreviewCursorWithEditor() {		//	MarkdownEditor でカーソルが移動した
	if( m_processing || isCursorCyncing() ) return;		//	再入禁止
	m_processing = true;
	setCursorCyncing();
	qDebug() << "MainWindow::syncPreviewCursorWithEditor()";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	m_processing = true;
	docWidget->m_editor->setProcessing(true);		//	再入禁止
	QTextCursor cursor = docWidget->m_editor->textCursor();
	QTextBlock block = cursor.block();
	int i = 0;
	QString text = block.text();
	static QRegularExpression re("^( *- |- \\[[ xX]\\] )");
	while( text.startsWith("```") ) {
		block = block.next();
		if( !block.isValid() ) {
			setCursorCyncing(false);
			m_processing = false;
			docWidget->m_editor->setProcessing(false);
			return;
		}
		text = block.text();
	}
	if( text.startsWith(u'#') ) {
		while( i < text.size() && text[i] == u'#' ) ++i;
		while( i < text.size() && text[i] == u' ' ) ++i;
	} else {
		QRegularExpressionMatch match = re.match(text);		//	"- ", "- [ ] " の場合
		if( match.hasMatch() ) {
			//i = match.capturedLength();
			while( i < text.size() && text[i] == u' ' ) ++i;
			i += 2;		//	skip "- ";
			if( i < text.size() && text[i] == u'[' )
				i += 4;
		}
	}
	if( i != 0 ) {
		//cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, i);
		text = text.mid(i);
	}
	int ix = cursor.columnNumber() - i;
	QString pat = text.mid(cursor.columnNumber() - i, 3);
	int curBlockNum = cursor.blockNumber();
	bool tail = false;
	if( pat.isEmpty() ) {
		tail = true;
		pat = text.right(3);
	}
	int nth = 1;
	while( block.isValid() && !block.text().startsWith("#") )	//	見出し行までブロック移動
		block = block.previous();
	if( !block.isValid() ) block = docWidget->m_editor->document()->begin();		//	最初のブロック
	int blockNum = block.blockNumber();
	if( !tail ) {
		QTextCursor cur = cursor;
		cur.setPosition(block.position());
		for(;;) {
			cur = docWidget->m_editor->document()->find(pat, cur);
			if( cur.isNull() || cur.position() >= cursor.position() ) break;
			++nth;
		}
	} else {
		while( block.blockNumber() < curBlockNum ) {
			if( block.text().endsWith(pat) )
				++nth;
			block = block.next();
			if( !block.isValid() ) break;
		}
	}
	docWidget->m_preview->setCursorAtNthPat(blockNum, pat, nth, tail);
	docWidget->m_editor->setProcessing(false);
	m_processing = false;
	setCursorCyncing(false);
}
#endif
//	エディタ → プレビュー カーソル位置同期
void MainWindow::onSrcPosContextChanged(const PosContext& context, const PosContext &acontext) {
	if( m_edittingInPreview ) return;
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_preview->setCursorByContext(context, acontext);
	//##qDebug() << "preview cursor.position() = " << docWidget->m_preview->textCursor().position();
}
//	プレビュー → エディタ カーソル位置同期
void MainWindow::onPrvPosContextChanged(const PosContext& context, const PosContext &acontext) {
	//qDebug() << "onPrvPosContextChanged()";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->setCursorByContext(context, acontext);
}
void MainWindow::zoomIn() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_editor->hasFocus() || (docWidget->m_diffMode && docWidget->m_diffview->hasFocus()) )
		onChangeEditorFontSize(1);
	else
		onChangePreviewFontSize(1);
}
void MainWindow::zoomOut() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_editor->hasFocus() || (docWidget->m_diffMode && docWidget->m_diffview->hasFocus()) )
		onChangeEditorFontSize(-1);
	else
		onChangePreviewFontSize(-1);
}
void MainWindow::onChangeEditorFontSize(int delta) {
	if( delta > 0 ) {
		g.m_editorFontSize = qMin(64, g.m_editorFontSize + 1);
	} else {
		g.m_editorFontSize = qMax(3, g.m_editorFontSize - 1);
	}
	statusBar()->showMessage(QString("editor font size = %1").arg(g.m_editorFontSize), 5000);
	QSettings settings;
	settings.setValue(KEY_EDITOR_FONT_SIZE, g.m_editorFontSize);
	updateEditorFontSize(g.m_editorFontSize);
}
void MainWindow::onChangePreviewFontSize(int delta) {
	if( delta > 0 ) {
		g.m_previewFontSize = qMin(64, g.m_previewFontSize + 1);
	} else {
		g.m_previewFontSize = qMax(3, g.m_previewFontSize - 1);
	}
	statusBar()->showMessage(QString("preview font size = %1").arg(g.m_previewFontSize), 5000);
	QSettings settings;
	settings.setValue(KEY_PREVIEW_FONT_SIZE, g.m_previewFontSize);
	updatePreviewFontSize(g.m_previewFontSize);
}
void MainWindow::updateEditorFontSize(int sz) {
	g.m_editorFontSize = sz;
	for(int i = 0; i < ui->tabWidget->count(); ++i) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(i);
		//docWidget->m_editor->setStyleSheet(QString("font-size: %1pt;  line-height: 120%;").arg(g.m_editorFontSize));
		QFont font = docWidget->m_editor->font();
		font.setPointSize(g.m_editorFontSize);
		font.setFixedPitch(true);	// 明示的に固定幅として扱う設定
		docWidget->m_editor->applyStyle(font);
		docWidget->m_diffview->applyStyle(font);
	}
}
void MainWindow::updatePreviewFontSize(int sz) {
	g.m_previewFontSize = sz;
	for(int i = 0; i < ui->tabWidget->count(); ++i) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(i);
		//docWidget->m_editor->setStyleSheet(QString("font-size: %1pt;  line-height: 120%;").arg(g.m_editorFontSize));
		QFont font = docWidget->m_preview->font();
		font.setPointSize(g.m_previewFontSize);
		docWidget->m_preview->setFont(font);
		//docWidget->m_preview->updateViewportMargines();
		//docWidget->m_preview->updateInlineColors();
		docWidget->m_preview->viewport()->update();		//	再表示
	}
}
void MainWindow::onMarkdownPreviewLineClicked(/*int nth,*/ bool checked) {
	//qDebug() << "MainWindow::onMarkdownPreviewLineClicked(" << nth << ")";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QTextBlock block = docWidget->m_editor->textCursor().block();
	if (!block.isValid()) return;
	QTextCursor cursor(block);
	QString text = block.text();
	static const QRegularExpression reCb(R"(^\s*[-*+]\s+\[([ xX])\])");
	auto m = reCb.match(text);
	if( !m.hasMatch() ) return;
	cursor.setPosition(block.position() + m.capturedStart(1));
	cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor);
	docWidget->m_editor->do_insertText(cursor, checked ? "x" : " ");
	// undone: 完了時は (YYYY-MM-DD) を付加？
#if 0
	statusBar()->showMessage(QString("html block num = %1").arg(bln));
	auto table = docWidget->m_htmlComvertor.getBlockNumTohtmlLineNum();
	for(int i = 0; i < table.size(); ++i) {
		if( table[i] >= bln ) {
			return;
		}
	}
#endif
}
void MainWindow::onTextInsertedAtPreview(QString txt) {
	//##qDebug() << "MainWindow::onTextInsertedAtPreview(" << txt << ")";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_incrementalUpdating ) return;
	m_edittingInPreview = true;
	QTextCursor cursor = docWidget->m_editor->textCursor();
	//m_processing = true;
	docWidget->m_editor->setIgnoreCC(true);
	//cursor.insertText(txt);
	docWidget->m_editor->do_insertText(cursor, txt);
	docWidget->m_editor->setTextCursor(cursor);
	docWidget->m_editor->setIgnoreCC(false);
	//m_processing = false;
	m_edittingInPreview = false;
	//syncPreviewCursorWithEditor();
	//onSrcPosContextChanged();
	//docWidget->m_editor->onCursorPosChanged();
	docWidget->m_editor->syncPreviewCursorFromEditor();
}
//	削除対象範囲が &nbsp; の途中にかかる場合は、残骸（"&nbsp" 等）を残さないよう
//	&nbsp; 全体を削除範囲に含める。選択が無い場合はカーソル位置の1文字を削除対象とする。
static void expandRangeForNbsp(QTextCursor &cursor, QTextDocument *doc) {
	int from, to;
	if( cursor.hasSelection() ) {
		from = cursor.selectionStart();
		to = cursor.selectionEnd();
	} else {
		from = cursor.position();
		to = from + 1;
		if( from >= doc->characterCount() - 1 ) return;		//	文書末尾では前方削除の対象が無い
	}
	const int from0 = from, to0 = to;
	QTextBlock block = doc->findBlock(from);
	while( block.isValid() && block.position() <= to ) {
		const int bt = blockType(block);
		if( bt == BT_DEFAULT || bt == BT_HEADING || bt == BT_LIST || bt == BT_CHECKBOX ||
			bt == BT_NUMLIST || bt == BT_TABLE || bt == BT_CELL || bt == BT_CELL_DQ )
		{
			const QString btext = block.text();
			for( int s = btext.indexOf("&nbsp;"); s >= 0; s = btext.indexOf("&nbsp;", s + 1) ) {
				const int es = block.position() + s;			//	&nbsp; 開始位置
				const int ee = es + (int)strlen("&nbsp;");		//	&nbsp; 終了位置
				if( es < to && from < ee ) {					//	削除範囲と重なる場合
					if( from > es ) from = es;
					if( to < ee ) to = ee;
				}
			}
		}
		if( block.position() + block.text().size() >= to ) break;
		block = block.next();
	}
	if( from != from0 || to != to0 ) {
		cursor.setPosition(from);
		cursor.setPosition(to, QTextCursor::KeepAnchor);
	}
}
//	[#1295] プレビューでの削除で、削除対象が &nbsp; だったために行末に通常空白だけが残った場合は、
//	最後の通常空白を &nbsp; に置き換え、正規形（行末空白列では最後の1個だけが &nbsp;）に戻す。
static void renormalizeTrailingNbsp(MarkdownEditor *editor, QTextCursor &cursor) {
	const QTextBlock block = cursor.block();
	const int bt = blockType(block);
	if( bt != BT_DEFAULT && bt != BT_HEADING && bt != BT_LIST && bt != BT_CHECKBOX && bt != BT_NUMLIST )
		return;
	const QString btext = block.text();
	if( cursor.position() != block.position() + btext.size() ) return;	//	削除が行末で終わった場合のみ対象
	if( !btext.endsWith(u' ') ) return;		//	行末が通常空白の場合のみ（&nbsp; は ';' 終端なので対象外）
	cursor.setPosition(block.position() + btext.size() - 1);
	cursor.setPosition(block.position() + btext.size(), QTextCursor::KeepAnchor);
	editor->do_insertText(cursor, "&nbsp;");
}
void MainWindow::onTextRemovedAtPreview(int charsRemoved) {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_incrementalUpdating ) return;
	QScopedValueRollback<bool> editGuard(m_edittingInPreview, true);
	docWidget->m_editor->setIgnoreCC(true);
	QTextCursor cursor = docWidget->m_editor->textCursor();
	int from = cursor.position();
	cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, charsRemoved);
	int to = cursor.position();
	//	プレビュー上の空白はエディタ側では &nbsp;（6文字）に対応する。削除範囲が &nbsp; の
	//	途中にかかる場合は、残骸（"&nbsp" 等）を残さないよう &nbsp; 全体を削除範囲に広げる。
	QTextBlock block = docWidget->m_editor->document()->findBlock(from);
	while( block.isValid() && block.position() <= to ) {
		const int bt = blockType(block);
		if( bt == BT_DEFAULT || bt == BT_HEADING || bt == BT_LIST || bt == BT_CHECKBOX ||
			bt == BT_NUMLIST || bt == BT_TABLE || bt == BT_CELL || bt == BT_CELL_DQ )
		{
			const QString btext = block.text();
			for( int s = btext.indexOf("&nbsp;"); s >= 0; s = btext.indexOf("&nbsp;", s + 1) ) {
				const int es = block.position() + s;			//	&nbsp; 開始位置
				const int ee = es + (int)strlen("&nbsp;");		//	&nbsp; 終了位置
				if( es < to && from < ee ) {					//	削除範囲と重なる場合
					if( from > es ) from = es;
					if( to < ee ) to = ee;
				}
			}
		}
		if( block.position() + block.text().size() >= to ) break;
		block = block.next();
	}
	cursor.setPosition(from);
	cursor.setPosition(to, QTextCursor::KeepAnchor);
	docWidget->m_editor->openUndoBlock();
	docWidget->m_editor->do_deleteText(cursor);
	renormalizeTrailingNbsp(docWidget->m_editor, cursor);
	docWidget->m_editor->closeUndoBlock();
	docWidget->m_editor->setTextCursor(cursor);
	docWidget->m_editor->setIgnoreCC(false);
}
void MainWindow::onDel_pressed(bool ctrl) {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_incrementalUpdating ) return;
	QTextCursor cursor = docWidget->m_editor->textCursor();
	docWidget->m_editor->openUndoBlock();
	if( cursor.hasSelection() ) {
		//cursor.deleteChar();
		expandRangeForNbsp(cursor, docWidget->m_editor->document());
		docWidget->m_editor->do_deleteText(cursor);
	} else {
		if( ctrl )
			docWidget->m_editor->deleteWord();
		else {
			auto pos = cursor.position();
			if( pos > 0 && docWidget->m_editor->document()->characterAt(pos-1) == '\\' ) {
				cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor);
				docWidget->m_editor->do_deleteText(cursor);
			}
			expandRangeForNbsp(cursor, docWidget->m_editor->document());
			//cursor.deleteChar();
			docWidget->m_editor->do_deleteText(cursor);
		}
	}
	renormalizeTrailingNbsp(docWidget->m_editor, cursor);
	docWidget->m_editor->closeUndoBlock();
	docWidget->m_editor->setTextCursor(cursor);
}
void MainWindow::onEnter_pressed() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_incrementalUpdating ) return;
	docWidget->m_editor->insertEnter();
	//QTextCursor cursor = docWidget->m_editor->textCursor();
	//cursor.insertText("\n");
	//docWidget->m_editor->setTextCursor(cursor);
}
void MainWindow::onTab_pressed() {
	onAction_Indent();
}
//	[#1302] プレビューでの BS でリストマーカー全体を削除すべき場合に、その長さ（インデント含む）を返す。
//	条件：カーソルがリスト項目の本文先頭（マーカー直後）にあるか、ブロック全体がマーカーのみ。
//	末尾の空白だけを消すとマーカーのみの行が残り、プレビュー側のリスト構造とカーソル対応が壊れるため。
static int listMarkerBSLength(const QTextCursor &cursor) {
	QTextBlock block = cursor.block();
	const uchar bt = blockType(block);
	if( bt != BT_LIST && bt != BT_CHECKBOX && bt != BT_NUMLIST && bt != BT_DEFAULT )
		return 0;
	const QString text = block.text();
	const int rel = cursor.position() - block.position();
	if( bt != BT_DEFAULT ) {
		static const QRegularExpression reMarker("^\\s*(?:[-*+]|\\d{1,9}[.)])(?:\\s*\\[[ xX]\\])?\\s+");
		auto m = reMarker.match(text);
		if( m.hasMatch() && rel == m.capturedEnd(0) )
			return rel;		//	本文先頭：マーカー部（ブロック先頭からカーソルまで）を削除
	}
	static const QRegularExpression reBareMarker("^\\s*(?:[-*+]|\\d{1,9}[.)])(?:\\s*\\[[ xX]\\])?\\s*$");
	auto m = reBareMarker.match(text);
	if( m.hasMatch() && rel <= (int)text.size() )
		return (int)text.size();	//	マーカーのみの行：行全体のマーカーを削除
	return 0;
}
void MainWindow::onBS_pressed(bool ctrl) {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_incrementalUpdating ) return;
	QTextCursor cursor = docWidget->m_editor->textCursor();
	docWidget->m_editor->openUndoBlock();
	if( cursor.hasSelection() ) {
		//cursor.deleteChar();
		expandRangeForNbsp(cursor, docWidget->m_editor->document());
		docWidget->m_editor->do_deleteText(cursor);
	} else {
		if( ctrl )
			docWidget->m_editor->backSpaceWord();
		else if( int markerLen = listMarkerBSLength(cursor) ) {		//	[#1302]
			QTextBlock block = cursor.block();
			cursor.setPosition(block.position());
			cursor.setPosition(block.position() + markerLen, QTextCursor::KeepAnchor);
			docWidget->m_editor->do_deleteText(cursor);
		} else {
			auto pos = cursor.position();
			if( pos > 1 && docWidget->m_editor->document()->characterAt(pos-2) == '\\' )
				cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, 2);
			else
				cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, 1);
			if( cursor.hasSelection() ) {		//	[#1282] 文書先頭では選択が作られないので削除しない
				expandRangeForNbsp(cursor, docWidget->m_editor->document());
				docWidget->m_editor->do_deleteText(cursor);
			}
#if 0
			auto pos = cursor.position();
			if( pos > 1 && docWidget->m_editor->document()->characterAt(pos-2) == '\\' ) {
				cursor.deletePreviousChar();
			}
			cursor.deletePreviousChar();
#endif
		}
	}
	renormalizeTrailingNbsp(docWidget->m_editor, cursor);
	docWidget->m_editor->closeUndoBlock();
	docWidget->m_editor->setTextCursor(cursor);
	//syncPreviewCursorWithEditor();
}
void MainWindow::onCutTriggered() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->cut();
}
void MainWindow::onUndoTriggered() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->do_undo();
}
void MainWindow::onRedoTriggered() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->do_redo();
}
void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
	// ドラッグされているデータがファイル（URL）を含んでいるかチェック
	if (event->mimeData()->hasUrls()) {
		// 受け入れる（カーソルが「コピー」や「リンク」の形に変わる）
		event->acceptProposedAction();
	}
}
bool isImageFile(const QString &fullPath) {
	static const QStringList imageExtensions = {
        "png", "jpg", "jpeg", "bmp", "gif", "svg", "webp"
    };
	QFileInfo info(fullPath);
	return imageExtensions.contains(info.suffix().toLower());
}
void MainWindow::dropEvent(QDropEvent *event)
{
	const QList<QUrl> urls = event->mimeData()->urls();    // ドロップされたデータのURLリストを取得
	//if (urls.isEmpty()) return;
	for(const QUrl &url : urls ) {
		if( !url.isLocalFile() )
			continue;
		QString fullPath = url.toLocalFile();
		if( fullPath.isEmpty() || QFileInfo(fullPath).isDir() )
			continue;
		//##qDebug() << "dropped fullPath = " << fullPath;
		if( isImageFile(fullPath) ) {
			//
		} else
			do_open("", fullPath);
	}
}
#if 0
QSplitter *MainWindow::getCurTabSplitter() {
	auto docWidget = ui->tabWidget->currentWidget();
	if( docWidget == nullptr ) return nullptr;
	return docWidget->findChild<QSplitter*>();
}
#endif
DocWidget *MainWindow::getCurDocWidget() {
	//int ix = ui->tabWidget->currentIndex();
	//auto ptr = (DocWidget*)ui->tabWidget->widget(ix);
	return (DocWidget*)ui->tabWidget->currentWidget();
}
//DocWidget *MainWindow::findDocWidget(const QString& fullPath) {
//	for(int ix = 0; ix < ui->tabWidget->count(); ++ix) {
//	}
//}

void MainWindow::onAboutToShow_Insert() {
	QMenu *menu = qobject_cast<QMenu*>(sender());
    if (!menu) return;
    QList<QAction*> acts = menu->actions();
    if( acts.size() >= 3 ) {
		QString today = QDate::currentDate().toString("yyyy-MM-dd");
		acts[0]->setText("&1 " + today);
		today = QDate::currentDate().toString("MM-dd");
		acts[1]->setText("&2 " + today);
		today = QDate::currentDate().toString("dd-MMM-yyyy");
		acts[2]->setText("&3 " + today);
    }
}
void MainWindow::onAboutToShow_FavoriteFiles() {
	//ui->menu_FavoriteFiles->clear();
	QList<QAction*> actions = ui->menu_FavoriteFiles->actions();
	for (int i = 2; i < actions.size(); ++i) {
	    QAction* act = actions.at(i);
	    ui->menu_FavoriteFiles->removeAction(act);
	    delete act;
	}
	QSettings settings;
	QStringList favoriteFilePaths = settings.value(KEY_FAVORITE_FILES).toStringList();
	int k = 0;
	QString key;
	for(const QString &fullPath : favoriteFilePaths) {
		if (++k <= 10)
			key = QString::number(k % 10);
		else
			key = QChar(u'A' + k - 11);
		QAction *act = ui->menu_FavoriteFiles->addAction("&" + key + " " + fullPath);
		connect(act, &QAction::triggered, this, [this, fullPath]() {
			QSettings settings;
	        QStringList favoriteFilePaths = settings.value(KEY_FAVORITE_FILES).toStringList();
	        favoriteFilePaths.removeAll(fullPath);
			QString pathArg = fullPath;
			if( !do_open("", pathArg) ) {
				//	ファイル削除などで、ファイルオープンできなかった場合
			} else {
				//	Undone: オープンしたファイルをリスト先頭に移動
				favoriteFilePaths.push_front(fullPath);
			}
	        settings.setValue(KEY_FAVORITE_FILES, favoriteFilePaths);
		});
	}
}
void MainWindow::onAboutToShow_RecentFiles() {
	//qDebug() << "MainWindow::onAboutToShow_RecentFiles()";
	ui->menu_RecentFiles->clear();
	QSettings settings;
	QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
	int k = 0;
	QString key;
	for(const QString &fullPathRaw : recentFilePaths) {
		if (++k <= 10)
			key = QString::number(k % 10);
		else
			key = QChar(u'A' + k - 11);
		QString fullPath = QDir::cleanPath(fullPathRaw);
		QAction *act = ui->menu_RecentFiles->addAction("&" + key + " " + fullPath);
		connect(act, &QAction::triggered, this, [this, fullPath]() {
			QString pathArg = fullPath;
			if( !do_open("", pathArg) ) {
				//	ファイル削除などで、ファイルオープンできなかった場合
				QSettings settings;
		        QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
		        recentFilePaths.removeAll(fullPath);
		        settings.setValue(KEY_RECENT_FILES, recentFilePaths);
			}
		});
	}
}
void MainWindow::onAction_AddThisFavorite() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr || docWidget->m_fullPath.isEmpty() )
		return;
	QSettings settings;
	QStringList favoriteFilePaths = settings.value(KEY_FAVORITE_FILES).toStringList();
	int ix;
	while( (ix = favoriteFilePaths.indexOf(docWidget->m_fullPath)) >= 0 )
		favoriteFilePaths.removeAt(ix);
	favoriteFilePaths.push_front(docWidget->m_fullPath);
	while( favoriteFilePaths.size() > N_FAVORITE_FILES ) favoriteFilePaths.pop_back();
	settings.setValue(KEY_FAVORITE_FILES, favoriteFilePaths);
}
void MainWindow::onAction_MarkdownCheatSheet() {
	do_output(g.m_japanese ? R"(
マークダウン書式：
# タイトル
## 大見出し
### 中見出し
本文...
**ボールド** *イタリック* ~~打ち消し線~~
1. 連番
- リスト
- [ ] チェックボックス
リンク: [テキスト](url) or [テキスト](filename.md#見出し)
画像: ![テキスト](image.png) or 画像ペースト
表組み:
|見出し|見出し|
|-----:|------|
|   123|abc   |

```CSV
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
罫線モード: Shift + F5
　罫線描画: Ctrl + 上下左右キー
　罫線消去: Ctrl + Shift + 上下左右キー
)" : R"(
Markdown syntax:
# Title
## Heading 1
### Heading 2
Body text...
**Bold** *Italic* ~~Strikethrough~~
1. Numbered list
- Bullet list
- [ ] Checkbox
Link: [Text](url) or [Text](filename.md#heading)
Image: ![Text](image.png) or Paste image
Table:
|Header|Header|
|-----:|------|
|   123|abc   |

```CSV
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
Keisen mode: Shift + F5
　Draw: Ctrl + Arrow keys
　Erase: Ctrl + Shift + Arrow keys
)" );
}
void MainWindow::onAction_ViCheatSheet() {
	do_output(R"(viMarkdown — Vi Cheat Sheet
 
MODE
  i/a/o/O  insert before/after/below/above   I/A  line start/end
  s/S/cc   delete char/line and insert       Esc  command mode
 
MOTION
  h/j/k/l  left/down/up/right                0/^/$   line start(col0)/nonblank/end
  w/W/b/B  next/prev word/WORD               gg/G/{n}G  top/bottom/line n
  e/E      end of word/WORD                  H/M/L   screen top/mid/bottom
  f/F{c}   find char forward/backward        ]]/[[   next/prev heading
  t/T{c}   till char forward/backward        ;/,     repeat f/F/t/T  fwd/rev
  %        matching bracket
 
EDIT
  x/X      del char at/before                r{c}/R  replace char / mode
  D/dd     del to EOL / del line             C/cc    change to EOL / change line
  d{m}     del to motion                     c{m}    change to motion
  yy/Y     yank line                         y{m}    yank to motion
  p/P      paste after/before                J       join lines
  >>/<<    indent/unindent                   ~       toggle case
  u/U      undo/redo                         .       repeat last edit
 
SEARCH
  /{pat}   search forward                    ?{pat}  search backward  
  *        search word under cursor          n/N     next/prev match  
 
SCROLL / FOLD
  z.  center           zEnter  to top        z-  to bottom
  za  toggle fold      zc  close fold        zo  open fold
  zM  close all folds  zR  open all folds

EX
  :w[rite]  save                          :q[uit]/!   quit / force quit
  :{n}      jump to line n                :{r}d[elete] delete range
  :{r}p     print lines                   :{r}P       print with line nums
  :{r}s/pat/rep/[g]  substitute           :{r}g/pat/cmd  global execution
  :{r}nu[mber]       number lines         :w filename        save as
  Up/Down     command history  
 
  Range {r} modifiers:
    {num}   line num         .  current line     $  last line
    /pat/   match fwd        ?pat? match bwd     +n/-n  relative offset
    ;       range separator  
 
COUNT  {n}{cmd} repeats n times.  {n}op{m}move multiplies (2d3w = 6 words).
)" );
}
void MainWindow::onAction_Help() {
	//##qDebug() << "appDir = " << QCoreApplication::applicationDirPath();
	QDir dir = QCoreApplication::applicationDirPath();		//	viMarkdown/viMarkdown/x64/Debug or Release
//#ifdef	_DEBUG
#ifdef Q_OS_WIN
//#ifdef _WIN32
	if( IsDebuggerPresent() ) {
		dir.cdUp();			//	viMarkdown/viMarkdown/x64
		dir.cdUp();			//	viMarkdown/viMarkdown
		dir.cdUp();			//	viMarkdown
	}
#endif
//#endif
	const QString relDir = g.m_japanese ? QStringLiteral("docs/ja") : QStringLiteral("docs");
	if( !dir.cd(relDir) ) {
		QMessageBox::warning(this, tr("Help"), tr("Help directory not found:\n%1/%2").arg(dir.path(), relDir));
		return;
	}
	const QString helpPath = dir.filePath(QStringLiteral("help.md"));
	if( !QFileInfo::exists(helpPath) ) {
		QMessageBox::warning(this, tr("Help"), tr("Help file not found:\n%1").arg(helpPath));
		return;
	}
	do_open("", helpPath, QString(), true);
}
void MainWindow::onAction_Language() {
	LangDialog dlg(this);
	if (dlg.exec() == QDialog::Accepted) {
	} else {
	}
}
void MainWindow::onAction_Settings() {
	do_settings(0);
}
void MainWindow::onAction_ColorSettings() {
	do_settings(1);
}
void MainWindow::do_settings(int page) {
	Global g0 = g;
	SettingsDialog dlg(this, page);
	connect(&dlg, &SettingsDialog::settingsChanged, this, &MainWindow::onSettingsChanged);
	//dlg.setPage(page);
	if (dlg.exec() == QDialog::Accepted) {
	    save_settings();
	    ui->calendarWidget->setFirstDayOfWeek((Qt::DayOfWeek)g.m_firstDayOfWeek);
	} else {
		g = g0;
		ui->calendarWidget->setFirstDayOfWeek((Qt::DayOfWeek)g.m_firstDayOfWeek);
		onSettingsChanged();
	}
}
void MainWindow::onSettingsChanged() {
	updateEditorFontSize(g.m_editorFontSize);
	updatePreviewFontSize(g.m_previewFontSize);
	ui->calendarWidget->update();
}
void MainWindow::onAction_Exit() {
	this->close(); // メインウィンドウを閉じる
}
void MainWindow::onAction_New() {
	//##qDebug() << "MainWindow::onAction_New()";
#if 1
	static int nwin = 1;
	MainWindow *newWin = new MainWindow();
    newWin->setAttribute(Qt::WA_DeleteOnClose);		// ウィンドウが閉じられたときにメモリを自動解放
    newWin->restoreGeometry(this->saveGeometry());
    QPoint newPos = newWin->pos() + QPoint(20*nwin, 20*nwin);
    nwin = (nwin % 10) + 1;
    newWin->move(newPos);
    newWin->show();
#else
	addTab(QString("無題-%1").arg(++m_tab_number));
#endif
}
void MainWindow::onAction_NewTab() {
	addTab(QString("vmd-%1").arg(++m_tab_number));
}
void MainWindow::addTab(const QString &title, const QString fullPath, const QString txt,
							bool withBOM, QStringConverter::Encoding encoding,
							bool readOnly)
{
	auto docWidget = newTabWidget(title, fullPath, readOnly);		//	新規タブ生成
	docWidget->m_withBOM = withBOM;
	docWidget->m_encoding = encoding;
	docWidget->m_readOnly = readOnly;
	int ix = ui->tabWidget->addTab(docWidget, title);		//	新規タブを追加
	ui->tabWidget->setCurrentIndex(ix);				//	新規タブをカレントに
	if( !fullPath.isEmpty() ) 
		ui->tabWidget->setTabToolTip(ix, fullPath);
	MarkdownEditor *mdEditor = getCurDocWidget()->m_editor;
	if( !txt.isEmpty() ) {
		mdEditor->setPlainText(txt);
		mdEditor->document()->setModified(false);
	}
	mdEditor->setFocus();
	addTopItemToTreeWidget(title, fullPath);
	appendToDocLoc(docWidget->m_title, docWidget->m_fullPath, mdEditor->textCursor().position());
	printDocLocHist();
}
void MainWindow::addTopItemToTreeWidget(const QString &title, const QString fullPath) {
	QTreeWidgetItem *item = new QTreeWidgetItem();
	item->setIcon(0, QIcon(":/MainWindow/images/markdown_48.png"));
	item->setText(0, title);
	item->setData(0, Qt::UserRole, fullPath);
	if( !fullPath.isEmpty() )
		item->setToolTip(0, fullPath);
	ui->treeWidget->addTopLevelItem(item);
}
void MainWindow::onAction_Open() {
	QString fullPath = QFileDialog::getOpenFileName(
		this,
		"open File",			// ダイアログのタイトル
		QDir::currentPath(),		// 初期ディレクトリ
		"markdown file (*.md *.markdown);;text file(*.txt);;all(*.*)"	// フィルター
	);

	if (!fullPath.isEmpty()) {
		//##qDebug() << "path = " << fullPath;
		do_open("", fullPath);
	}
}
static bool sameFilePath(const QString &a, const QString &b) {
	if( a.isEmpty() || b.isEmpty() ) return false;
	const QString na = QDir::cleanPath(QFileInfo(a).absoluteFilePath());
	const QString nb = QDir::cleanPath(QFileInfo(b).absoluteFilePath());
#ifdef Q_OS_WIN
	return na.compare(nb, Qt::CaseInsensitive) == 0;
#else
	return na == nb;
#endif
}
int MainWindow::tabIndexOf(const QString& title, const QString& fullPath) {
	for(int ix = 0; ix < ui->tabWidget->count(); ++ix) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
		if( fullPath.isEmpty() ) {
			if( docWidget->m_title == title )
				return ix;
		} else {
			if( sameFilePath(docWidget->m_fullPath, fullPath) )
				return ix;
		}
	}
	return -1;
}
//	#1217: fullPath がいずれかのタブの diff 比較相手であれば、そのタブのインデックスを返す
int MainWindow::diffPeerTabIndexOf(const QString& fullPath) {
	if( fullPath.isEmpty() ) return -1;
	for(int ix = 0; ix < ui->tabWidget->count(); ++ix) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
		if( docWidget->m_diffMode && sameFilePath(docWidget->m_diffPeerFullPath, fullPath) )
			return ix;
	}
	return -1;
}
void MainWindow::addToRecentFiles(const QString& fullPath) {
	QSettings settings;
	QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
	int ix;
	while( (ix = recentFilePaths.indexOf(fullPath)) >= 0 )
		recentFilePaths.removeAt(ix);
	recentFilePaths.push_front(fullPath);
	while( recentFilePaths.size() > N_RECENT_FILES ) recentFilePaths.pop_back();
	settings.setValue(KEY_RECENT_FILES, recentFilePaths);
}
static bool readTextFile(const QString &fullPath, QString &content, bool &withBOM, QStringConverter::Encoding &encoding) {
	QFile file(fullPath);
	if( !file.open(QIODevice::ReadOnly) )
		return false;
	const QByteArray raw = file.readAll();
	file.close();

	withBOM = false;
	encoding = QStringConverter::Utf8;
	qsizetype dataStart = 0;

	if( raw.size() >= 3 && raw.startsWith("\xEF\xBB\xBF") ) {
		withBOM = true;
		encoding = QStringConverter::Utf8;
		dataStart = 3;
	} else if( raw.size() >= 2 && raw.startsWith("\xFF\xFE") ) {
		withBOM = true;
		encoding = QStringConverter::Utf16LE;
		dataStart = 2;
	} else if( raw.size() >= 2 && raw.startsWith("\xFE\xFF") ) {
		withBOM = true;
		encoding = QStringConverter::Utf16BE;
		dataStart = 2;
	} else if( raw.size() >= 2 && (raw.size() % 2) == 0 ) {
		//	BOM なし UTF-16LE / UTF-16BE の自動判定：
		//	NUL バイトが奇数番目に偏っていれば UTF-16LE、偶数番目に偏っていれば UTF-16BE
		const qsizetype sampleLen = qMin<qsizetype>(raw.size(), 4096);
		int evenNul = 0, oddNul = 0;
		for( qsizetype i = 0; i + 1 < sampleLen; i += 2 ) {
			if( raw[i] == '\0' ) ++evenNul;
			if( raw[i + 1] == '\0' ) ++oddNul;
		}
		if( oddNul > 0 && evenNul == 0 )
			encoding = QStringConverter::Utf16LE;
		else if( evenNul > 0 && oddNul == 0 )
			encoding = QStringConverter::Utf16BE;
		else if( oddNul >= 4 && oddNul > evenNul * 4 )
			encoding = QStringConverter::Utf16LE;
		else if( evenNul >= 4 && evenNul > oddNul * 4 )
			encoding = QStringConverter::Utf16BE;
	}

	QStringDecoder decoder(encoding);
	QString decoded = decoder.decode(QByteArrayView(raw).sliced(dataStart));
	if( !withBOM && encoding == QStringConverter::Utf8 && decoder.hasError() ) {
		encoding = QStringConverter::System;
		QStringDecoder sysDec(encoding);
		decoded = sysDec.decode(QByteArrayView(raw).sliced(dataStart));
	}
	content = decoded;
	content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	content.replace(QChar('\r'), QChar('\n'));
	return true;
}
void MainWindow::do_load(const QString& fullPath) {
	int tix = tabIndexOf("", fullPath);
	if( tix < 0 ) return;
	DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(tix);
	if( docWidget == nullptr || docWidget->m_saving ) return;		//	保存中はリロードしない
	if( QFileInfo::exists(fullPath) && !m_watcher->files().contains(fullPath) )
		m_watcher->addPath(fullPath);
	QString content;
	bool withBOM = false;
	QStringConverter::Encoding encoding = QStringConverter::Utf8;
	if( !readTextFile(fullPath, content, withBOM, encoding) ) {
		QMessageBox::warning(this, tr("Error"), tr("Cannot open file:\n%1").arg(fullPath));
		return;
	}
	QFileInfo loadedFi(fullPath);
	docWidget->m_lastFileMtime = loadedFi.lastModified();
	docWidget->m_lastFileSize = loadedFi.size();
	docWidget->m_withBOM = withBOM;
	docWidget->m_encoding = encoding;
	docWidget->m_editor->setDummyInserted(false);
	docWidget->m_editor->diffBlockNumbers().clear();
	docWidget->m_editor->diffFlags().clear();
	docWidget->m_editor->clearNDummyLines();
	docWidget->m_editor->setPlainText(content);
	docWidget->m_editor->initUndoMgr();
	docWidget->setModified(false);
	ui->tabWidget->setTabText(tix, docWidget->m_title);
	updateUndoRedoEnabled();
}
void MainWindow::removeTopLevelItem(DocWidget* docWidget) {
	QTreeWidgetItem *top = findTopLevelItemByFullPath(docWidget->m_title, docWidget->m_fullPath);
	if( top != nullptr ) {
		delete top;			//	TreeWidget から top アイテム以下をすべて削除
	}
}
void MainWindow::close_empty_doc() {
	for(int ix = 0; ix < ui->tabWidget->count(); ++ix) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
		if( docWidget != nullptr && docWidget->m_fullPath.isEmpty() && !docWidget->isModified()) {
			if( docWidget->m_editor->toPlainText().isEmpty() ) {
				removeHistoryEntries(docWidget->m_title, docWidget->m_fullPath,
										docWidget->m_editor->textCursor().position());		//	履歴から削除
				ui->tabWidget->removeTab(ix);		//	空の無名ドキュメントを削除
				--ix;
				removeTopLevelItem(docWidget);
				if( gvi.m_prevFocusWidget != nullptr && (gvi.m_prevFocusWidget == docWidget || docWidget->isAncestorOf(gvi.m_prevFocusWidget)) )
					gvi.m_prevFocusWidget = nullptr;
				docWidget->deleteLater();
			}
		}
	}
}
void MainWindow::do_open_pl(const QString fullPath, int ln) {		//	ln: 0 orgin
	if( !do_open("", fullPath) ) return;
	DocWidget *docWidget = getCurDocWidget();;
	if( docWidget == nullptr ) return;
	QTextBlock block = docWidget->m_editor->document()->findBlockByNumber(ln);
	if( !block.isValid() ) return;
	QTextCursor cursor(block);
	docWidget->m_editor->setTextCursor(cursor);
	docWidget->m_editor->ensureCursorVisible();
}
bool MainWindow::do_open(const QString& title0, const QString& fullPath, const QString name, bool readOnly) {
	//##qDebug() << "do_open(" << title0 << ", " << fullPath << ")";
	if (fullPath.startsWith("http://") || fullPath.startsWith("https://")) {
        QDesktopServices::openUrl(QUrl(fullPath));
        return true;
	}
	if( title0.isEmpty() && fullPath.isEmpty() ) {		//	現文書内ジャンプ
		if( !name.isEmpty() ) {
			DocWidget *docWidget = getCurDocWidget();;
			if( docWidget != nullptr ) {
				//appendToDocLoc(docWidget->m_title, docWidget->m_fullPath, docWidget->m_editor->linkClickedPos());	//	ジャンプ前位置
				docWidget->m_editor->jumpToHeading(name);
				appendToDocLoc(docWidget->m_title, docWidget->m_fullPath, docWidget->m_editor->textCursor().position());	//	ジャンプ後位置
				docWidget->m_editor->scrollToTop(docWidget->m_editor->textCursor());
				//	プレビューのリンククリック時は、プレビュー側の処理中フラグが立っている間に同期が呼ばれ棄却されるため、イベント処理完了後に同期する（v0.3 #1412）
				QTimer::singleShot(0, docWidget, [this, docWidget]() {
					docWidget->m_editor->syncPreviewCursorFromEditor();	//	#0862: プレビュー側カーソルも見出し位置へ同期
					syncEditorPreviewScroll();
				});
				printDocLocHist();
			}
		}
		return true;
	}
	int tix = tabIndexOf(title0, fullPath);
	if( tix >= 0 ) {		//	すでにオープン済み
		ui->tabWidget->setCurrentIndex(tix);
		if( !name.isEmpty() ) {
			DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(tix);
			docWidget->m_editor->jumpToHeading(name);
			//	自タブへのリンクでは現文書内ジャンプと同じ棄却が起きるため、イベント処理完了後に同期する（v0.3 #1412）
			QTimer::singleShot(0, docWidget, [docWidget]() {
				docWidget->m_editor->syncPreviewCursorFromEditor();	//	#0862: プレビュー側カーソルも見出し位置へ同期
			});
		}
		return true;
	}
	int pix = diffPeerTabIndexOf(fullPath);
	if( pix >= 0 ) {
		ui->tabWidget->setCurrentIndex(pix);	//	diff 中のタブへ誘導
		//	「diff 比較相手として使用中」の通知（文言は要検討）
		QString mess = QString(tr("'%1'\nis in use as a diff peer.\nIt cannot be opened separately while diff is in progress.")).arg(fullPath);
		QMessageBox::information(this, "confirmation", mess);
		return true;
	}
	QFileInfo checkFile(fullPath);
	if( !checkFile.exists() ) {
		QString mess = QString(tr("'%1'\nFile does not exist.\nDo you want to create it?")).arg(fullPath);
		//QString mess = QString("'%1'\nファイルが存在しません。\n新規作成しますか？").arg(fullPath);
		auto reply = QMessageBox::question(this, "confirmation", mess,
                                   QMessageBox::Yes | QMessageBox::No);
		if( reply != QMessageBox::Yes ) return false;
		//newTabWidget(fullPath, fullPath);
		QFileInfo fileInfo(fullPath);
		QString title = fileInfo.fileName();
		title.remove(QRegularExpression("\\.md$"));
		addTab(title, fullPath);
		return true;
	}
	m_opening_file = true;
	QString content;
	bool withBOM = false;
	QStringConverter::Encoding encoding = QStringConverter::Utf8;
	if( !readTextFile(fullPath, content, withBOM, encoding) ) {
		m_opening_file = false;
		QMessageBox::warning(this, tr("Error"), tr("Cannot open file:\n%1").arg(fullPath));
		return false;
	}
	QFileInfo fileInfo(fullPath);
	QString title = fileInfo.fileName();
	title.remove(QRegularExpression("\\.md$"));
	do_open_sub(title, fullPath, name, content, withBOM, encoding, readOnly);
	m_opening_file = false;
	//docWidget->m_opening = false;
	return true;
}
void MainWindow::do_open_sub(const QString& title, const QString& fullPath, const QString name,
								const QString& content, bool withBOM, QStringConverter::Encoding encoding, bool readOnly) {
	addTab(title, fullPath, content, withBOM, encoding, readOnly);
	updateOutlineTree();
	QFileInfo fileInfo(fullPath);
	QDir::setCurrent(fileInfo.path());
	//##qDebug() << "setCurrent(" << fileInfo.path() << ")";
	bool exists = fileInfo.exists();
	if( exists )
		m_watcher->addPath(fullPath);

	DocWidget *docWidget = getCurDocWidget();
	if( docWidget != nullptr ) {
		if( exists ) {
			docWidget->m_lastFileMtime = fileInfo.lastModified();
			docWidget->m_lastFileSize = fileInfo.size();
		}
		docWidget->m_editor->jumpToHeading(name);
		docWidget->m_editor->rehighlight();
		docWidget->m_editor->document()->setModified(false);
	}
	if( exists )
		addToRecentFiles(fullPath);
	close_empty_doc();
}
void MainWindow::onAction_Save() {
	do_save();
}
void MainWindow::onAction_SaveAs() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QTreeWidgetItem *top = findTopLevelItemByFullPath(docWidget->m_title, docWidget->m_fullPath);
	do_save(true);
	if( top != nullptr )
		top->setToolTip(0, docWidget->m_fullPath);
}
void MainWindow::onAction_SaveAll() {
	for(int ix = 0; ix < ui->tabWidget->count(); ++ix) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
		if( docWidget == nullptr ) continue;
		if( docWidget->isModified() )
			do_save(false, ix);
		if( docWidget->m_diffMode && docWidget->m_diffview != nullptr && docWidget->m_diffview->document()->isModified() )
			saveDiffPeer(docWidget);
	}
}
bool MainWindow::do_save(bool fDialog, int ix) {
	if( ix < 0 )
		ix = ui->tabWidget->currentIndex();
	if( ix < 0 ) return false;
	DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
	if( docWidget == nullptr ) return false;
	QString fullPath = docWidget->m_fullPath;
	const bool isSaveAsOrNew = (fDialog || fullPath.isEmpty());
	QString oldFullPath = fullPath;
	QString oldTitle = docWidget->m_title;
	if( isSaveAsOrNew ) {		//	強制ダイアログ || フルパスを持っていない場合
		QString path = QDir::currentPath();	  // カレントディレクトリ
		QString title = docWidget->getTitle();
		if( !title.isEmpty() )
			path += "/" + title;
		fullPath = QFileDialog::getSaveFileName(
						this,				   // 親ウィジェット（メインウィンドウがあれば this）
						"Save File",		 // ダイアログのタイトル
						path,
						"markdown (*.md)"  // ファイルフィルタ
						,nullptr // 選択されたフィルタを保存する変数（不要なら nullptr）
		                ,QFileDialog::DontUseNativeDialog
					);
		if( fullPath.isEmpty() ) return false;
		QFileInfo fi(fullPath);
		if (fi.suffix().isEmpty()) {
			fullPath += ".md";
			if( QFileInfo::exists(fullPath) ) {
				auto reply = QMessageBox::question(
					this,
					tr("Confirm overwrite"),
					tr("'%1' already exists.\nDo you want to overwrite it?").arg(fullPath),
					QMessageBox::Yes | QMessageBox::No,
					QMessageBox::No);
				if( reply != QMessageBox::Yes )
					return false;
			}
		}
		int otherTab = tabIndexOf("", fullPath);
		int peerTab = diffPeerTabIndexOf(fullPath);
		if( (otherTab >= 0 && otherTab != ix) || (peerTab >= 0 && peerTab != ix) ) {
			QMessageBox::warning(this, tr("Save File"),
				tr("The file is already open in another tab:\n%1").arg(fullPath));
			return false;
		}
	}
	if( !do_save(fullPath, ix) )
		return false;
	if( isSaveAsOrNew ) {
		docWidget->m_fullPath = fullPath;
		QFileInfo fileInfo(fullPath);
		QString title2 = fileInfo.fileName();
		title2.remove(QRegularExpression("\\.md$"));
		docWidget->m_title = title2;
		ui->tabWidget->setTabText(ix, docWidget->m_title);
		ui->tabWidget->setTabToolTip(ix, fullPath);
		if( docWidget->m_titleLabel != nullptr )
			docWidget->m_titleLabel->setText(fileInfo.fileName());
		QTreeWidgetItem *top = findTopLevelItemByFullPath(oldTitle, oldFullPath);
		if( top != nullptr ) {
			top->setText(0, docWidget->m_title);
			top->setData(0, Qt::UserRole, fullPath);	//	[#0299] アイテム側のパスも新しいパスに更新する（古いままだとクリック時のタブ検索が一致しない）
		}
		if( !oldFullPath.isEmpty() && oldFullPath != fullPath )		//	ファイル名変更
			m_watcher->removePath(oldFullPath);
		if( oldFullPath.isEmpty() || oldFullPath != fullPath )
			m_watcher->addPath(fullPath);
		QFileInfo savedFi(fullPath);
		docWidget->m_lastFileMtime = savedFi.lastModified();
		docWidget->m_lastFileSize = savedFi.size();
		docWidget->setModified(false);
		docWidget->m_hasSaved = true;
	}
	return true;
}
int parseMdFile(const QString fullPath, DayInfo &di);

bool MainWindow::do_save(const QString& fullPath, int ix) {
	if( ix < 0 )
		ix = ui->tabWidget->currentIndex();
	if( ix < 0 ) return false;
	DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
	if( docWidget == nullptr ) return false;
	QString absTarget = QDir::cleanPath(QFileInfo(fullPath).absoluteFilePath());
	bool isSameFile = sameFilePath(docWidget->m_fullPath, fullPath);
	docWidget->m_saving = true;
	if( isSameFile )
		m_watcher->removePath(fullPath);		//	一旦ウォッチリストから外す
	bool saved = false;
	QSaveFile file(fullPath);
	file.setDirectWriteFallback(true);
	if (file.open(QIODevice::WriteOnly)) {
		QTextStream out(&file);
		out.setEncoding(docWidget->m_encoding); 
		out.setGenerateByteOrderMark(docWidget->m_withBOM);
		MarkdownEditor *mdEditor = docWidget->m_editor;
		QString outText;
		if( docWidget->m_diffMode && mdEditor->dummyInserted() ) {
			//	diff 表示中はダミー行を除いて保存する（v0.3 #1388）
			//	ダミー行は常に空行。テキストがある行は実テキストなので除かない（#1255 のガードと同様）
			QStringList lines;
			for(QTextBlock block = mdEditor->document()->firstBlock(); block.isValid(); block = block.next()) {
				if( isDummyLine(mdEditor, block) && block.text().isEmpty() ) continue;
				lines << block.text();
			}
			outText = lines.join(u'\n');
		} else
			outText = mdEditor->toPlainText();
#ifdef Q_OS_WIN
		outText.replace(QChar('\n'), QStringLiteral("\r\n"));
#endif
		out << outText;
		out.flush();
		if (out.status() == QTextStream::Ok && file.commit()) {
			saved = true;
			addToRecentFiles(absTarget);
			if( isSameFile ) {
				QFileInfo savedFi(fullPath);
				docWidget->m_lastFileMtime = savedFi.lastModified();
				docWidget->m_lastFileSize = savedFi.size();
				docWidget->setModified(false);		//	保存済み
				ui->tabWidget->setTabText(ix, docWidget->m_title);
				docWidget->m_hasSaved = true;		//	保存済み for 自動更新
			}
			statusBar()->showMessage(tr("Saved: %1").arg(fullPath), 5000);
		} else {
			QMessageBox::warning(this, tr("Error"), tr("Cannot write file:\n%1").arg(fullPath));
			statusBar()->showMessage(tr("Cannot write file: %1").arg(fullPath), 5000);
		}
	} else {
		QMessageBox::warning(this, tr("Error"), tr("Cannot write file:\n%1").arg(fullPath));
		statusBar()->showMessage(tr("Cannot write file: %1").arg(fullPath), 5000);
	}
	docWidget->m_saving = false;
	if( isSameFile )
		m_watcher->addPath(fullPath);
	if( saved && !g.m_defaultDir.isEmpty() ) {
		QFileInfo fi(absTarget);
		QDate date = QDate::fromString(fi.baseName(), "yyyyMMdd");
		if( fi.suffix().compare("md", Qt::CaseInsensitive) == 0 && date.isValid() ) {
			QString expectedDir = QDir::cleanPath(QString("%1/diary/%2/%3")
				.arg(g.m_defaultDir)
				.arg(date.year(), 4, 10, QChar('0'))
				.arg(date.month(), 2, 10, QChar('0')));
			if( QDir::cleanPath(fi.absolutePath()).compare(expectedDir, Qt::CaseInsensitive) == 0 ) {
				DayInfo di;
				di.m_lastModified = fi.lastModified();
				parseMdFile(absTarget, di);
				ui->calendarWidget->setDayInfoMap(date, di);
				QTextCharFormat hasDiaryFormat;
				hasDiaryFormat.setBackground(Qt::transparent);
				ui->calendarWidget->setDateTextFormat(date, hasDiaryFormat);
				ui->calendarWidget->update();
			}
		}
	}
	return saved;
}
void MainWindow::onAction_ExportAsPDF() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QString title;
	if( !docWidget->m_fullPath.isEmpty() ) title = docWidget->m_title;
	QString fileName = QFileDialog::getSaveFileName(this, "export as PDF", title, "PDF Files (*.pdf)");
    if (fileName.isEmpty()) return;

    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(fileName);

    if( docWidget->m_docType == DocType::Plain || docWidget->m_diffMode )
        docWidget->m_editor->print(&printer);
    else
        docWidget->m_preview->print(&printer);
    statusBar()->showMessage(tr("PDF export completed."), 5000);
}
void MainWindow::onAction_Close() {
	//##qDebug() << "MainWindow::onAction_Close()";
	do_close();
}
bool MainWindow::confirmAndSave(DocWidget *docWidget) {
	if( docWidget == nullptr ) return true;
	const int ix = ui->tabWidget->indexOf(docWidget);
	if( docWidget->isModified() ) {
		if( ix >= 0 )
			ui->tabWidget->setCurrentIndex(ix);
		QString name = docWidget->m_fullPath.isEmpty() ? docWidget->m_title : docWidget->m_fullPath;
		QString mess = QString(tr("The document '%1' has been modified.\nDo you want to save your changes ?")).arg(name);
		QMessageBox::StandardButton reply = QMessageBox::question(this,
							  tr("Confirm save"),
							  mess,
							  QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
		if (reply == QMessageBox::Yes) {
			if( !do_save(false, ix) )
				return false;
		} else if (reply == QMessageBox::Cancel) {
			return false;
		}
	}
	if( docWidget->m_diffMode && docWidget->m_diffview != nullptr && docWidget->m_diffview->document()->isModified() ) {
		if( ix >= 0 )
			ui->tabWidget->setCurrentIndex(ix);
		if( !confirmSaveDiffPeer(docWidget) )
			return false;
	}
	return true;
}
void MainWindow::do_close(bool forced) {
	DocWidget *docWidget = getCurDocWidget();
	if (docWidget == nullptr) return;
	if( !forced && !confirmAndSave(docWidget) )
		return;
	int ix = ui->tabWidget->currentIndex();
	if (ix >= 0)
		ui->tabWidget->removeTab(ix);
	removeTopLevelItem(docWidget);
	if( !docWidget->m_fullPath.isEmpty() )
		m_watcher->removePath(docWidget->m_fullPath);
	if( !docWidget->m_diffPeerFullPath.isEmpty() )
		m_watcher->removePath(docWidget->m_diffPeerFullPath);
	if( gvi.m_prevFocusWidget != nullptr && (gvi.m_prevFocusWidget == docWidget || docWidget->isAncestorOf(gvi.m_prevFocusWidget)) )
		gvi.m_prevFocusWidget = nullptr;
	docWidget->deleteLater();
	DocWidget *curDocWidget = getCurDocWidget();
	if( curDocWidget != nullptr )
		curDocWidget->m_editor->setFocus();	//	アクティブになったタブのエディタにフォーカスを移す（#1276）
}
int parseMdFile(const QString fullPath, DayInfo &di) {
	QFile file(fullPath);
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return 0;
	QString content = file.readAll();
	QStringList lst = content.split('\n');
	file.close();
	int nUndone = 0;
	int nDone = 0;
	for(auto txt: lst) {
		auto txt2 = txt.trimmed();
		if( txt2.startsWith("- [ ] ") ) ++nUndone;
		else if( txt2.startsWith("- [x] ", Qt::CaseInsensitive) ) ++nDone;
	}
	di.m_totalTodoCount = nUndone + nDone;
	di.m_openTodoCount = nUndone;
	if( nUndone != 0 ) return DIARY_UNDONE;
	if( nDone != 0 ) return DIARY_ALLDONE;
	return DIARY_NORMAL;
}
void MainWindow::onCalendarPageChanged(int year, int month) {
	QString dirPath = QString("%1/diary/%2/%3")
                        .arg(g.m_defaultDir)
                        .arg(year, 4, 10, QChar('0'))
                        .arg(month, 2, 10, QChar('0'));

    QDir dir(dirPath);
    if (!dir.exists()) {
        return; // ディレクトリが存在しなければ終了
    }
    QStringList filters;
    filters << "*.md";
    QFileInfoList fileList = dir.entryInfoList(filters, QDir::Files);
    QTextCharFormat hasDiaryFormat, hasUndoneFormat, hasAlldoneFormat;
    hasDiaryFormat.setBackground(Qt::transparent); // 透明
    //hasDiaryFormat.setBackground(QColor(220, 235, 252)); // 薄い青色 (#DCEBFC)
    //hasDiaryFormat.setForeground(QColor(0, 51, 102));    // 濃い青色の文字（見やすさ向上）
    //hasDiaryFormat.setFontWeight(QFont::Bold);           // 太字
    hasUndoneFormat.setBackground(QColor(252, 192, 192));	// 薄い赤色 (#FCc0c0)
    hasAlldoneFormat.setBackground(QColor(192, 252, 192));	// 薄い緑色 (#FCc0c0)
    for (const QFileInfo &fileInfo : fileList) {
        // 例: "20260803.md" のベース名 "20260803" を取得
        QString baseName = fileInfo.baseName(); 
        QDate date = QDate::fromString(baseName, "yyyyMMdd");
        if (date.isValid()) {
        	DayInfo di;
        	di.m_lastModified = fileInfo.lastModified();
        	auto type = parseMdFile(fileInfo.absoluteFilePath(), di);
            ui->calendarWidget->setDayInfoMap(date, di);
            ui->calendarWidget->setDateTextFormat(date, hasDiaryFormat);
            // 背景を薄青強調
            //ui->calendarWidget->setDateTextFormat(date,
            //							type == DIARY_UNDONE ? hasUndoneFormat :
            //							type == DIARY_ALLDONE ? hasAlldoneFormat : hasDiaryFormat);
        }
    }
}
void MainWindow::onCalendarClicked(QDate date) {
	//qDebug() << date;
	//if( date == QDate::currentDate() )
	//	onAction_TodaysDiary();
	do_openDiary(date);
}
void MainWindow::onAction_TodaysDiary() {
	//QDate today = QDate::currentDate();
	do_openDiary(QDate::currentDate());
}
void MainWindow::do_openDiary(QDate date) {
    QString yearStr  = date.toString("yyyy");
    QString monthStr = date.toString("MM");
    QString dateStr  = date.toString("yyyyMMdd");
	QString dir = QString("%1/diary/%2/%3").arg(g.m_defaultDir, yearStr, monthStr);
	//qDebug() << "dir = " << dir;
	QDir diaryDir(dir);
    if (!diaryDir.exists()) {
        if (!diaryDir.mkpath(".")) { // mkpath("整ったパス") で階層ごと作成
            return;
        }
    }
    QString filePath = QString("%1/%2.md").arg(dir, dateStr);
    int ix = tabIndexOf("", filePath);
    if( ix >= 0 ) {
        ui->tabWidget->setCurrentIndex(ix);
        return;
    }
    int pix = diffPeerTabIndexOf(filePath);
    if( pix >= 0 ) {
        ui->tabWidget->setCurrentIndex(pix);
        QString mess = QString(tr("'%1'\nis in use as a diff peer.\nIt cannot be opened separately while diff is in progress.")).arg(filePath);
        QMessageBox::information(this, "confirmation", mess);
        return;
    }
    QFile file(filePath);
    if (!file.exists()) {	//	日付.md が存在しない場合
    	QString templatePath = g.m_defaultDir + "/diary/template.md";
	    QFile templateFile(templatePath);
	    if (!templateFile.exists()) {		//	日記テンプレートファイルが無い場合
	        QFileInfo tFileInfo(templatePath);
	        tFileInfo.dir().mkpath("."); // ディレクトリが無ければ自動作成
	        if (templateFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
	            QTextStream tOut(&templateFile);
	            tOut.setEncoding(QStringConverter::Utf8);
	            tOut << "# {{yyyy-MM-dd}}\n\n## Todo\n- [ ] \n\n## Notes\n- \n\n";
	            templateFile.close();
	        }
	    }
	    QString content;	//	日付.md 内容
	    if (templateFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
	        QTextStream in(&templateFile);
	        in.setEncoding(QStringConverter::Utf8);
	        content = in.readAll();
	        templateFile.close();
	    } else {
	        // 読み込みに失敗した場合のフォールバック用デフォルト文章
	        content = "# {{yyyy-MM-dd}}\n\n## Todo\n- [ ] \n\n## Notes\n- \n\n";
	    }
	    bool converted = false;
	    auto lst = content.split('\n');
	    // 1行目に "{{" が無く、"yyyy" がある場合
	    if (!lst[0].contains("{{") && lst[0].contains("yyyy")) {
	        // "yyyy[^ ]*" にマッチする部分を {{...}} で囲む
	        // ※ Qtの replace では \0 が「マッチした文字列全体」を表します
	        static const QRegularExpression legacyDateRegex(R"((yyyy.*))");
	        lst[0].replace(legacyDateRegex, R"({{\1}})");
	        converted = true;
	    }
	    //lst[0] = date.toString(lst[0]);
	    //content = date.toString(content);
	    content = lst.join('\n');
	    if( converted ) {
		    QFile templateFile(templatePath);
		    if (templateFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
		        QTextStream out(&templateFile);
			    out.setEncoding(QStringConverter::Utf8);
			    out << content;
		        templateFile.close();
		    }
	    }
	    static const QRegularExpression re(R"(\{\{(.+?)\}\})");
		auto match = re.match(content);
		while (match.hasMatch()) {
		    QString format = match.captured(1);           // "yyyy-MM-dd" などのテキストを取得
		    QString dateStr = date.toString(format);      // 日付に変換
		    
		    // {{yyyy-MM-dd}} 全体を変換後の日付に置換
		    content.replace(match.capturedStart(0), match.capturedLength(0), dateStr);
		    
		    // 置換した位置の次から再検索
		    match = re.match(content, match.capturedStart(0) + dateStr.length());
		}
#if 0
        if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream out(&file);
            out.setEncoding(QStringConverter::Utf8);
			out << content;
            //out << QString("# %1\n\n## Todo\n- [ ] \n\n## Notes\n- \n\n").arg(date.toString("yyyy-MM-dd"));
            file.close();
            qDebug() << "Created todays diary file:" << filePath;
        }
#endif
        do_open_sub(dateStr, filePath, QString(), content, true, QStringConverter::Utf8, false);
    } else {
	    do_open("", filePath);		// 日記ファイルをエディタで開く
    }
}
void MainWindow::onAction_Print() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dialog(&printer, this);
    dialog.setWindowTitle("print Markdown");
    if (dialog.exec() == QDialog::Accepted) {
        if( docWidget->m_docType == DocType::Plain || docWidget->m_diffMode )
            docWidget->m_editor->print(&printer);
        else
            docWidget->m_preview->print(&printer);
    }
}
bool isCheckbox(const QString txt, int s) {
	if( s < 0 || s + 4 > txt.size() ) return false;
	return txt[s] == '[' && (txt[s+1] == ' ' || txt[s+1] == 'x' || txt[s+1] == 'X') && txt[s+2] == ']' && txt[s+3] == ' ';
}
int isCheckboxBlock(const QTextBlock& block) {		//	空白+ "- [{ xX}] " で始まるか？ return 0 for not List, 1以上 for 文字数
	const QString txt = block.text();
	int i = 0;
	while( i < txt.size() && txt[i] == ' ' ) ++i;
	if( txt.size() < i + 6 || !txt.mid(i).startsWith("- ") ) return 0;
	if( !isCheckbox(txt, i + 2) ) return 0;
	return i + 6;
}
int isListBlock(const QTextBlock& block) {		//	空白+ "- " で始まるか？ return 0 for not List, 1以上 for 文字数
	const QString txt = block.text();
	int i = 0;
	while( i < txt.size() && txt[i] == ' ' ) ++i;
	if( !txt.mid(i).startsWith("- ") ) return 0;
	return i + 2;
}
int isNumListBlock(const QTextBlock& block) {		//	空白+ "数字+. " で始まるか？ return 0 for not NumList, 1以上 for 文字数
	const QString txt = block.text();
	int i = 0;
	while( i < txt.size() && txt[i] == ' ' ) ++i;
	int j = i;
	while( j < txt.size() && txt[j] >= QChar('0') && txt[j] <= QChar('9') ) ++j;
	if( j == i ) return 0;
	if( !txt.mid(j).startsWith(". ") ) return 0;
	return j + 2;
}
//	選択範囲（またはカーソル行）に対応する実在ブロック範囲 [startBlock, endBlock] を求める。
//	diff 表示中にダミー行が混在している場合は、始点・終点を実在行へ寄せた上でダミー行を除去してから返す。
//	対象がダミー行のみの場合は false を返す。
static bool resolveLineBlockRange(DocWidget *docWidget, MarkdownEditor *mdEditor, QTextBlock &startBlock, QTextBlock &endBlock) {
	QTextCursor cursor = mdEditor->textCursor();
	QTextDocument *doc = mdEditor->document();
	int startPos = cursor.selectionStart();
	int endPos = cursor.selectionEnd();
	startBlock = doc->findBlock(startPos);
	endBlock = doc->findBlock(endPos);
	if (endPos > startPos && endPos == endBlock.position())
		endBlock = endBlock.previous();		//	最終ブロック修正
	if (!startBlock.isValid() || !endBlock.isValid())
		return false;
	if (docWidget->m_diffMode && (docWidget->m_editor->dummyInserted() || docWidget->m_diffview->dummyInserted())) {
		while (startBlock.isValid() && startBlock.blockNumber() <= endBlock.blockNumber() && isDummyLine(mdEditor, startBlock))
			startBlock = startBlock.next();
		while (endBlock.isValid() && endBlock.blockNumber() >= startBlock.blockNumber() && isDummyLine(mdEditor, endBlock))
			endBlock = endBlock.previous();
		if (!startBlock.isValid() || !endBlock.isValid() || startBlock.blockNumber() > endBlock.blockNumber())
			return false;
		const auto &vbn = mdEditor->diffBlockNumbers();
		int sbn = startBlock.blockNumber();
		int ebn = endBlock.blockNumber();
		int physStart = (sbn >= 0 && sbn < (int)vbn.size()) ? vbn[sbn] : -1;
		int physEnd   = (ebn >= 0 && ebn < (int)vbn.size()) ? vbn[ebn] : -1;
		docWidget->m_editor->removeAllDummyLines();
		docWidget->m_diffview->removeAllDummyLines();
		if (physStart >= 0 && physEnd >= 0) {
			startBlock = doc->findBlockByNumber(physStart);
			endBlock   = doc->findBlockByNumber(physEnd);
		}
		if (!startBlock.isValid() || !endBlock.isValid() || startBlock.blockNumber() > endBlock.blockNumber())
			return false;
	}
	return true;
}
void MainWindow::onAction_Indent() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	//	[v0.3 #1392] diff 表示中は、フォーカスのあるビューに対して処理する（v0.3 #1267 と同様）
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		mdEditor = docWidget->m_diffview;
	QTextBlock startBlock, endBlock;
	if( !resolveLineBlockRange(docWidget, mdEditor, startBlock, endBlock) ) return;
	QTextCursor cursor = mdEditor->textCursor();
	mdEditor->openUndoBlock();
	cursor.beginEditBlock();
	QTextBlock currentBlock = startBlock;
	while (currentBlock.isValid() && currentBlock.blockNumber() <= endBlock.blockNumber()) {
		cursor.setPosition(currentBlock.position());	//	行頭位置
		mdEditor->do_insertText(cursor, "  ");
		//cursor.insertText("  ");
		currentBlock = currentBlock.next();		// 次のブロックへ
	}
	if( startBlock < endBlock ) {
		cursor.setPosition(startBlock.position());	//	行頭位置
		if( endBlock.next().isValid() ) {
			cursor.setPosition(endBlock.next().position(), QTextCursor::KeepAnchor);	//	行頭位置
		} else {
			cursor.setPosition(endBlock.position(), QTextCursor::KeepAnchor);
			cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
		}
	} else {
		cursor.setPosition(startBlock.position());
		cursor.movePosition(QTextCursor::EndOfBlock);
	}
	mdEditor->setTextCursor(cursor);
	cursor.endEditBlock();
	mdEditor->closeUndoBlock();
}
void MainWindow::onAction_UnIndent() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	//	[v0.3 #1392] diff 表示中は、フォーカスのあるビューに対して処理する（v0.3 #1267 と同様）
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		mdEditor = docWidget->m_diffview;
	QTextBlock startBlock, endBlock;
	if( !resolveLineBlockRange(docWidget, mdEditor, startBlock, endBlock) ) return;
	QTextCursor cursor = mdEditor->textCursor();
	mdEditor->openUndoBlock();
	cursor.beginEditBlock();
	QTextBlock currentBlock = startBlock;
	while (currentBlock.isValid() && currentBlock.blockNumber() <= endBlock.blockNumber()) {
		cursor.setPosition(currentBlock.position());	//	行頭位置
		if( currentBlock.text().startsWith("  ") ) {
			cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 2);
			//cursor.removeSelectedText();
			mdEditor->do_deleteText(cursor);
		} else if( currentBlock.text().startsWith(" ") ) {
			cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 1);
			//cursor.removeSelectedText();
			mdEditor->do_deleteText(cursor);
		}
		currentBlock = currentBlock.next();		// 次のブロックへ
	}
	if( startBlock < endBlock ) {
		cursor.setPosition(startBlock.position());	//	行頭位置
		if( endBlock.next().isValid() ) {
			cursor.setPosition(endBlock.next().position(), QTextCursor::KeepAnchor);	//	行頭位置
		} else {
			cursor.setPosition(endBlock.position(), QTextCursor::KeepAnchor);
			cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
		}
	} else {
		cursor.setPosition(startBlock.position());
		cursor.movePosition(QTextCursor::EndOfBlock);
	}
	mdEditor->setTextCursor(cursor);
	cursor.endEditBlock();
	mdEditor->closeUndoBlock();
}
static int leadingSpacesCount(const QTextBlock& block) {
	const QString txt = block.text();
	int i = 0;
	while( i < txt.size() && txt[i] == ' ' ) ++i;
	return i;
}
void MainWindow::onAction_Checkbox() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		mdEditor = docWidget->m_diffview;
	bool hadSelection = mdEditor->textCursor().hasSelection();
	QTextBlock startBlock, endBlock;
	if( !resolveLineBlockRange(docWidget, mdEditor, startBlock, endBlock) ) return;
	QTextCursor cursor = mdEditor->textCursor();
	mdEditor->openUndoBlock();
	cursor.beginEditBlock();
	QTextBlock currentBlock = startBlock;
	bool remove_checkbox = isCheckboxBlock(currentBlock) != 0;
	while (currentBlock.isValid() && currentBlock.blockNumber() <= endBlock.blockNumber()) {
		cursor.setPosition(currentBlock.position());	//	行頭位置
		if( remove_checkbox ) {
			int n = isCheckboxBlock(currentBlock);
			if( n != 0 ) {
				cursor.setPosition(currentBlock.position() + n - 6);		//	行頭インデント空白を保持
				cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 6);
				mdEditor->do_deleteText(cursor);
				//cursor.removeSelectedText();
			}
		} else {
			if( !isCheckboxBlock(currentBlock) ) {
				int listLen = isListBlock(currentBlock);	//	空白+ "- "
				if( listLen > 0 ) {
					cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, listLen);
					mdEditor->do_insertText(cursor, "[ ] ");
					//cursor.insertText("[ ] ");
				} else {
					int sp = leadingSpacesCount(currentBlock);
					cursor.setPosition(currentBlock.position() + sp);		//	行頭インデント空白の後ろへ挿入
					mdEditor->do_insertText(cursor, "- [ ] ");
					//cursor.insertText("- [ ] ");
				}
			}
		}
		currentBlock = currentBlock.next();		// 次のブロックへ
	}
	cursor.setPosition(startBlock.position());	//	行頭位置
	if( !hadSelection ) {
		cursor.movePosition(QTextCursor::EndOfBlock);
	} else if( endBlock.next().isValid() ) {
		cursor.setPosition(endBlock.next().position(), QTextCursor::KeepAnchor);	//	行頭位置
	} else {
		cursor.setPosition(endBlock.position(), QTextCursor::KeepAnchor);
		cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
	}
	cursor.endEditBlock();
	mdEditor->setTextCursor(cursor);
	mdEditor->closeUndoBlock();
	this->activateWindow();
	mdEditor->setFocus();
}
void MainWindow::onAction_List() {
	//##qDebug() << "MainWindow::onAction_List()";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		mdEditor = docWidget->m_diffview;
	bool hadSelection = mdEditor->textCursor().hasSelection();
	QTextBlock startBlock, endBlock;
	if( !resolveLineBlockRange(docWidget, mdEditor, startBlock, endBlock) ) return;
	QTextCursor cursor = mdEditor->textCursor();
	mdEditor->openUndoBlock();
	cursor.beginEditBlock();
	QTextBlock currentBlock = startBlock;
	bool remove_list = isListBlock(currentBlock) != 0;
	while (currentBlock.isValid() && currentBlock.blockNumber() <= endBlock.blockNumber()) {
		cursor.setPosition(currentBlock.position());	//	行頭位置
		if( remove_list ) {
			int n = isListBlock(currentBlock);
			if( n != 0 ) {
				cursor.setPosition(currentBlock.position() + n - 2);		//	行頭インデント空白を保持
				cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 2);
				mdEditor->do_deleteText(cursor);
				//cursor.removeSelectedText();
			}
		} else {
			if( !isListBlock(currentBlock) ) {
				int n = isNumListBlock(currentBlock);	//	空白+ "数字+. "
				if( n > 0 ) {
					int sp = leadingSpacesCount(currentBlock);
					cursor.setPosition(currentBlock.position() + sp);		//	行頭インデント空白を保持
					cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, n - sp);
				} else {
					int sp = leadingSpacesCount(currentBlock);
					cursor.setPosition(currentBlock.position() + sp);		//	行頭インデント空白の後ろへ挿入
				}
				mdEditor->do_insertText(cursor, "- ");
				//cursor.insertText("- ");
			}
		}
		currentBlock = currentBlock.next();		// 次のブロックへ
	}
	cursor.setPosition(startBlock.position());	//	行頭位置
	if( !hadSelection ) {
		cursor.movePosition(QTextCursor::EndOfBlock);
	} else if( endBlock.next().isValid() ) {
		cursor.setPosition(endBlock.next().position(), QTextCursor::KeepAnchor);	//	行頭位置
	} else {
		cursor.setPosition(endBlock.position(), QTextCursor::KeepAnchor);
		cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
	}
	cursor.endEditBlock();
	mdEditor->setTextCursor(cursor);
	mdEditor->closeUndoBlock();
	this->activateWindow();
	mdEditor->setFocus();
}
void MainWindow::onAction_NumList() {
	//##qDebug() << "MainWindow::onAction_NumList()";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		mdEditor = docWidget->m_diffview;
	bool hadSelection = mdEditor->textCursor().hasSelection();
	QTextBlock startBlock, endBlock;
	if( !resolveLineBlockRange(docWidget, mdEditor, startBlock, endBlock) ) return;
	QTextCursor cursor = mdEditor->textCursor();
	mdEditor->openUndoBlock();
	cursor.beginEditBlock();
	QTextBlock currentBlock = startBlock;
	bool remove_list = isNumListBlock(currentBlock) != 0;
	while (currentBlock.isValid() && currentBlock.blockNumber() <= endBlock.blockNumber()) {
		cursor.setPosition(currentBlock.position());	//	行頭位置
		//cursor.movePosition(QTextCursor::StartOfBlock);			//	行頭移動　←　何故かうまく動作しない？？？
		if( remove_list ) {
			int n = isNumListBlock(currentBlock);
			if( n != 0 ) {
				int sp = leadingSpacesCount(currentBlock);
				cursor.setPosition(currentBlock.position() + sp);		//	行頭インデント空白を保持
				cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, n - sp);
				mdEditor->do_deleteText(cursor);
				//cursor.removeSelectedText();
			}
		} else {
			if( !isNumListBlock(currentBlock) ) {
				int n = isListBlock(currentBlock);	//	空白+ "- "
				if( n > 0 ) {
					cursor.setPosition(currentBlock.position() + n - 2);		//	2 for "- ".length()
					cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 2);
				} else {
					int sp = leadingSpacesCount(currentBlock);
					cursor.setPosition(currentBlock.position() + sp);		//	行頭インデント空白の後ろへ挿入
				}
				mdEditor->do_insertText(cursor, "1. ");
				//cursor.insertText("1. ");
			}
		}
		currentBlock = currentBlock.next();		// 次のブロックへ
	}
	cursor.setPosition(startBlock.position());	//	行頭位置
	if( !hadSelection ) {
		cursor.movePosition(QTextCursor::EndOfBlock);
	} else if( endBlock.next().isValid() ) {
		cursor.setPosition(endBlock.next().position(), QTextCursor::KeepAnchor);	//	行頭位置
	} else {
		cursor.setPosition(endBlock.position(), QTextCursor::KeepAnchor);
		cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
	}
	cursor.endEditBlock();
	mdEditor->closeUndoBlock();
	mdEditor->setTextCursor(cursor);
	this->activateWindow();
	mdEditor->setFocus();
}
bool isWrappedWith(const QTextCursor &cursor, const QString &delimiter) {
    if (!cursor.hasSelection() || delimiter.isEmpty()) {
        return false;
    }
    int start = cursor.selectionStart();
    int end = cursor.selectionEnd();
    int delLen = delimiter.length();
    QTextDocument *doc = cursor.document();
    // 1. 境界チェック：前後にデリミタ分の長さがあるか
    if (start < delLen || (end + delLen) > doc->characterCount() - 1) {
        return false;
    }
    // 2. 直前の文字列チェック
    for (int i = 0; i < delLen; ++i) {
        // start - delLen から delLen 分の文字を比較
        if (doc->characterAt(start - delLen + i) != delimiter.at(i)) {
            return false;
        }
    }
    // 3. 直後の文字列チェック
    for (int i = 0; i < delLen; ++i) {
        // end から delLen 分の文字を比較
        if (doc->characterAt(end + i) != delimiter.at(i)) {
            return false;
        }
    }
    return true;
}
//	選択前後に delimiter（** 等）を挿入
//	ただし、選択前後に delimiter がある場合は削除
void MainWindow::insertInline(const QString& delimiter) {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		mdEditor = docWidget->m_diffview;
	QTextCursor cursor = mdEditor->textCursor();
	if (cursor.hasSelection()) {
		// 2. 複数行にまたがっているかチェック
		QTextDocument *doc = mdEditor->document();
		// 選択範囲の「開始位置」と「終了位置」が属するブロック（行）を取得
		QTextBlock startBlock = doc->findBlock(cursor.selectionStart());
		QTextBlock endBlock   = doc->findBlock(cursor.selectionEnd());
		// ブロック番号が異なる場合＝複数行選択されている場合は無視
		if (startBlock.blockNumber() != endBlock.blockNumber())
			return;
		if (docWidget->m_diffMode && isDummyLine(mdEditor, startBlock))
			return;
		if( isWrappedWith(cursor, delimiter) ) {
			QString newText = cursor.selectedText();
		    int start = cursor.selectionStart() - delimiter.size();
		    int end = cursor.selectionEnd() + delimiter.size();
			cursor.setPosition(start);
			cursor.setPosition(end, QTextCursor::KeepAnchor);
			mdEditor->do_insertText(cursor, newText);
			//cursor.insertText(newText);
		} else {
			QString newText = delimiter + cursor.selectedText() + delimiter;
			mdEditor->do_insertText(cursor, newText);
			//cursor.insertText(newText);
		}
	} else {
		if (docWidget->m_diffMode && isDummyLine(mdEditor, cursor.block()))
			return;
		mdEditor->do_insertText(cursor, delimiter + delimiter);
		//cursor.insertText(delimiter + delimiter);
		cursor.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, delimiter.length());
	}
	mdEditor->setTextCursor(cursor);
}
void MainWindow::updateUndoRedoEnabled() {
	DocWidget *docWidget = getCurDocWidget();
	bool undoEnabled = false;
	bool redoEnabled = false;
	if( docWidget != nullptr ) {
		MarkdownEditor *editor = nullptr;
		QWidget *w = QApplication::focusWidget();
		if( w == docWidget->m_editor || w == docWidget->m_preview ) {
			undoEnabled = docWidget->m_editor->canUndo();
			redoEnabled = docWidget->m_editor->canRedo();
		} else if( w == docWidget->m_diffview ) {
			undoEnabled = docWidget->m_diffview->canUndo();
			redoEnabled = docWidget->m_diffview->canRedo();
		}
	}
	ui->action_Undo->setEnabled(undoEnabled);
	ui->action_Redo->setEnabled(redoEnabled);
}
void MainWindow::onAction_Undo() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	//	[#1267] diff 表示中は、フォーカスのあるビューに対して Undo する
	MarkdownEditor *editor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		editor = docWidget->m_diffview;
	editor->do_undo();
}
void MainWindow::onAction_Redo() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	//	[#1267] diff 表示中は、フォーカスのあるビューに対して Redo する
	MarkdownEditor *editor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		editor = docWidget->m_diffview;
	editor->do_redo();
}
void MainWindow::onAction_CopyVisibleText() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->copyVisibleText();
}
void MainWindow::onAction_Cut() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	//	[#1278] diff 表示中は、フォーカスのあるビューに対して Cut する
	MarkdownEditor *editor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		editor = docWidget->m_diffview;
	editor->cut();
}
void MainWindow::onAction_SelectAll() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *editor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		editor = docWidget->m_diffview;
	editor->selectAll();
}
void MainWindow::onAction_Paste() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	//	[#1268] diff 表示中は、フォーカスのあるビューに対して Paste する
	MarkdownEditor *editor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		editor = docWidget->m_diffview;
	editor->paste();
}
void MainWindow::onAction_Heading() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *editor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		editor = docWidget->m_diffview;
	QTextCursor cursor = editor->textCursor();
	if( docWidget->m_diffMode && isDummyLine(editor, cursor.block()) ) return;
	const QString buf = cursor.block().text();
	cursor.movePosition(QTextCursor::StartOfBlock);
	if( !buf.startsWith("#") ) {	//	ヘッダ行でない場合
		editor->do_insertText(cursor, "# ");
		//cursor.insertText("# ");
	} else {
		int h = 0;
		while( ++h < buf.size() && buf[h] == '#' ) {}
		if( h < 6 ) {
			cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, h);
			editor->do_insertText(cursor, "#");
			//cursor.insertText("#");
		} else {
			while( h < buf.size() && buf[h] == ' ' ) ++h;
			cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, h);
			editor->do_deleteText(cursor);
			//cursor.deleteChar();
		}
	}
	editor->setTextCursor(cursor);
}
void MainWindow::onAction_Bold() {
	insertInline("**");
}
void MainWindow::onAction_Italic() {
	insertInline("*");
}
void MainWindow::onAction_Strikethrough() {
	insertInline("~~");
}
void MainWindow::onAction_Link() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	MarkdownEditor *editor = docWidget->m_editor;
	if( docWidget->m_diffMode && QApplication::focusWidget() == docWidget->m_diffview )
		editor = docWidget->m_diffview;
	if( docWidget->m_diffMode && isDummyLine(editor, editor->textCursor().block()) ) return;
	editor->make_link();
}
void MainWindow::onAction_AlignCenter() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->onAlignCenter();
}
void MainWindow::onAction_AlignLeft() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->onAlignLeft();
}
void MainWindow::onAction_AlignRight() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->onAlignRight();
}
void MainWindow::onAction_ViKeybindings(bool checked) {
	g.m_viKeybindings = checked;
	save_settings();
}
void MainWindow::onAction_IgnoreCase(bool checked) {
	g.m_ignoreCase = checked;
	save_settings();
}
void MainWindow::onAction_RegExp(bool checked) {
	g.m_regexp = checked;
	save_settings();
}
void MainWindow::onAction_KeisenMode(bool checked) {
	m_keisenMode = checked;
	for(int ix = 0; ix < ui->tabWidget->count(); ++ix) {
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(ix);
		if( docWidget != nullptr )
			docWidget->m_editor->onKeisenMode(checked);
	}
}
void MainWindow::onAction_ThinKeisen(bool checked) {
	m_thickKeisen = !checked;
	updateThinThickCheck();
}
void MainWindow::onAction_ThickKeisen(bool checked) {
	m_thickKeisen = checked;
	updateThinThickCheck();
}
void MainWindow::updateThinThickCheck() {
	ui->action_ThinKeisen->setChecked(!m_thickKeisen);
	ui->action_ThickKeisen->setChecked(m_thickKeisen);
}
void MainWindow::updateSearchOptions() {
	ui->action_IgnoreCase->setChecked(g.m_ignoreCase);
	ui->action_RegExp->setChecked(g.m_regexp);
}
void MainWindow::onAction_OpenPrev() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->openPrev();
}
void MainWindow::onAction_OpenNext() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->openNext();
}
void MainWindow::onAction_HTML(bool checked) {
	//if( m_htmlMode ) return;
	m_htmlMode = checked;
	//updateHTMLModeCheck();
	updatePreview();
}
void MainWindow::onAction_Source(bool checked) {
	m_htmlMode = !checked;
	//updateHTMLModeCheck();
	updatePreview();
}
void MainWindow::onAction_TagJump() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	docWidget->m_editor->tagJump();
}
void MainWindow::onAction_OutlineBar(bool checked) {
	ui->outlineBar->setVisible(checked);
}
void MainWindow::onAction_CalendarBar(bool checked) {
	ui->calendarBar->setVisible(checked);
}
void MainWindow::onAction_FoldAll() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_diffMode ) return;
	QTextBlock block = docWidget->m_editor->document()->begin();
	while( block.isValid() ) {
		if( blockType(block) == BT_HEADING && block.isVisible() ) {
			do_fold(block);
			docWidget->m_editor->clearFoldLine();
		}
		block = block.next();
	}
	onMDTextChanged();
}
void MainWindow::onAction_UnfoldAll() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_diffMode ) return;
	QTextBlock block = docWidget->m_editor->document()->begin();
	while( block.isValid() ) {
		if( blockType(block) == BT_HEADING ) {
			do_unfold(block);
			QTextCursor cursor(block);
			docWidget->m_editor->drawFoldLine(cursor, block);
		}
		block = block.next();
	}
	onMDTextChanged();
}
void MainWindow::onAction_FocusOutline() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	ui->outlineBar->setVisible(true);
	ui->treeWidget->setFocus();
	QTreeWidgetItem* item = findTopLevelItemByFullPath(docWidget->m_title, docWidget->m_fullPath);
	if( item != nullptr )
		ui->treeWidget->setCurrentItem(item);
}
void MainWindow::onAction_OutputBar(bool checked) {
	ui->outputBar->setVisible(checked);
}
void MainWindow::onAction_ClearOutput() {
	QTextCursor cursor = ui->plainTextEdit->textCursor();
	cursor.movePosition(QTextCursor::Start);
	cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
	cursor.deleteChar();
	ui->plainTextEdit->setTextCursor(cursor);
}
void MainWindow::do_output(const QString& txt) {
	ui->outputBar->setVisible(true);
	//ui->plainTextEdit->appendPlainText(txt);
	QTextCursor cursor = ui->plainTextEdit->textCursor();
	cursor.movePosition(QTextCursor::End);
	cursor.insertText(txt);
	ui->plainTextEdit->setTextCursor(cursor);
}
void MainWindow::onAction_NextTab() {
	if( ui->tabWidget->count() <= 1 ) return;
	int tix = (ui->tabWidget->currentIndex() + 1) % ui->tabWidget->count();
	ui->tabWidget->setCurrentIndex(tix);
}
void MainWindow::onAction_PrevTab() {
	if( ui->tabWidget->count() <= 1 ) return;
	int tix = ui->tabWidget->currentIndex() - 1;
	if( tix < 0 ) tix = ui->tabWidget->count() - 1;
	ui->tabWidget->setCurrentIndex(tix);
}
void MainWindow::onAction_ToggleFocus() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_editor->hasFocus() ) {
		if( !docWidget->m_diffMode )
			docWidget->m_preview->setFocus();
		else
			docWidget->m_diffview->setFocus();
	} else
		docWidget->m_editor->setFocus();
	docWidget->m_editor->viewport()->update();
	if( docWidget->m_diffMode )
		docWidget->m_diffview->viewport()->update();
	else
		docWidget->m_preview->viewport()->update();
}
void MainWindow::onAction_SwitchToAltFile() {
	//auto fullPath = m_altFullPath;
	//m_altFullPath = m_curFullPath
	if( !m_altFullPath.isEmpty() )
		do_open("", m_altFullPath);
	else if( !m_altTitle.isEmpty() ) {
		//	m_altTitle 文書をアクティブに
		int ix = tabIndexOf(m_altTitle, m_altFullPath);
		if( ix >= 0 )
			ui->tabWidget->setCurrentIndex(ix);
	}
}
void MainWindow::onOutlineBarVisibilityChanged(bool v) {
	ui->action_OutlineBar->setChecked(v);
}
void MainWindow::onOutputBarVisibilityChanged(bool v) {
	ui->action_OutputBar->setChecked(v);
}
void MainWindow::onCalendarBarVisibilityChanged(bool v) {
	ui->action_CalendarBar->setChecked(v);
}
int MainWindow::treeItemToTabIndex(QTreeWidgetItem *current) {
	if( current == nullptr ) return -1;
	auto top = current;
	while( top->parent() != nullptr ) top = top->parent();		//	親のトップレベルアイテムまで移動
	QString fullPath = top->data(0, Qt::UserRole).toString();
	return tabIndexOf(top->text(0), fullPath);	//	[#0299] タイトル照合はトップレベルアイテムのテキストで行う（見出しアイテムのテキストでは未保存文書で一致しない）
}
void MainWindow::onTreeCurrentItemChanged(QTreeWidgetItem *current, QTreeWidgetItem *previous) {
	//if( current == nullptr ) return;
	//auto top = current;
	//while( top->parent() != nullptr ) top = top->parent();		//	親のトップレベルアイテムまで移動
	//QString fullPath = top->data(0, Qt::UserRole).toString();
	//int tix = tabIndexOf(current->text(0), fullPath);
	int tix = treeItemToTabIndex(current);
	if( tix >= 0 ) {
		ui->tabWidget->setCurrentIndex(tix);
		DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(tix);
		if( current->parent() == nullptr ) {	//	トップレベルアイテムの場合
			statusBar()->showMessage(docWidget->m_fullPath, 5000);
		} else {	//	見出しアイテムの場合
			MarkdownEditor *mdEditor = docWidget->m_editor;
			int ln = current->data(0, Qt::UserRole).toInt();			//	行番号　0 org.
			//QTextBlock block = mdEditor->document()->findBlockByLineNumber(ln);
			QTextBlock block = mdEditor->document()->findBlockByNumber(ln);
			if( !block.isValid() ) return;
			QTextCursor cursor = mdEditor->textCursor();
			cursor.setPosition(block.position());
			mdEditor->setTextCursor(cursor);
			//mdEditor->ensureCursorVisible();
			mdEditor->scrollToTop(cursor);
			//cursor = docWidget->m_preview->textCursor();
			//docWidget->m_preview->scrollToTop(cursor);
			syncEditorPreviewScroll();
		}
	}
}
void MainWindow::onTreeItemActivated(QTreeWidgetItem *current, int) {
	//##qDebug() << "MainWindow::onTreeItemActivated(QTreeWidgetItem *current, int)";
	int tix = treeItemToTabIndex(current);
	if( tix < 0 ) return;
	DocWidget *docWidget = (DocWidget*)ui->tabWidget->widget(tix);
	MarkdownEditor *mdEditor = docWidget->m_editor;
	mdEditor->setFocus();
}
void MainWindow::updatePreview() {
#if 0
	DocWidget *docWidget = getCurDocWidget();
	qDebug() << "docWidget = " << docWidget;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	MarkdownPreview* textEdit = docWidget->m_preview;
	QScrollBar *vScrollBar = textEdit->verticalScrollBar();
	int currentPos = vScrollBar->value();
	const QString &htmlText = docWidget->m_htmlComvertor.getHtmlText();
	if( m_htmlMode ) {
		textEdit->setHtml(htmlText);
		//textEdit->setHtml(mdEditor->toPlainText());
	} else
		textEdit->setPlainText(htmlText);
	vScrollBar->setValue(currentPos);
#endif
}
QTreeWidgetItem* MainWindow::findTopLevelItemByFullPath(const QString& title, const QString fullPath) {
	QTreeWidget *treeWidget = ui->treeWidget;
	int topCount = treeWidget->topLevelItemCount();
	for (int i = 0; i < topCount; ++i) {
		QTreeWidgetItem* item = treeWidget->topLevelItem(i);
		QString itemPath = item->data(0, Qt::UserRole).toString();
		if( itemPath.isEmpty() ) {
			if( item->text(0) == title )
				return item;
		} else if( itemPath == fullPath )
			return item;
	}
	return nullptr;
}
void expandAllChildren(QTreeWidgetItem *item) {
	if (!item) return;
	item->setExpanded(true);  // まず自身を展開
	for (int i = 0; i < item->childCount(); ++i) {
		QTreeWidgetItem *child = item->child(i);
		expandAllChildren(child);  // 子に対して再帰呼び出し
	}
}
void MainWindow::updateOutlineTree(DocWidget *target) {
	DocWidget *docWidget = (target != nullptr) ? target : getCurDocWidget();
	if( docWidget == nullptr ) return;
	if( docWidget->m_docType != DocType::Markdown ) return;
	//	現文書に対応するトップレベルアイテムへのポインタ取得
	QTreeWidgetItem* item0 = findTopLevelItemByFullPath(docWidget->m_title, docWidget->m_fullPath);
	if( item0 == nullptr ) return;
	qDeleteAll(item0->takeChildren());
	vector<QTreeWidgetItem*> parents(10, nullptr);		//	各レベルごとの親アイテムリスト
	parents[0] = item0;
	const QStringList &lst = docWidget->m_preview->getHeadings();
	const vector<int>& hLineNum = docWidget->getSrcHeadingsBlocks();
	static const QRegularExpression reHeadingPrefix("^ *[■●○◎★☆]\\s*");
	const int n = qMin<int>(lst.size(), static_cast<int>(hLineNum.size()) - 1);
	for(int i = 0; i < n; ++i) {
		if( lst[i].isEmpty() ) continue;
		int val = lst[i][0].unicode() - '0';
		if( val < 1 || val > 6 ) continue;
		QTreeWidgetItem *item2 = new QTreeWidgetItem();
		item2->setIcon(0, QIcon(":/MainWindow/images/small_square_48.png"));
		QString txt = lst[i].mid(1).remove(reHeadingPrefix);
		item2->setText(0, txt);
		item2->setData(0, Qt::UserRole, hLineNum[i+1]);
		int k = val - 1;
		while( k > 0 && parents[k] == nullptr ) --k;
		parents[k]->addChild(item2);
		parents[val] = item2;
		while( ++val < 10 ) parents[val] = nullptr;
	}
	expandAllChildren(item0);
}
void MainWindow::onModificationChanged(bool b) {
	//	変更された文書のタブを更新する（:merge で複数ファイルを適用すると、カレントでないタブの文書が変更される場合があるため）
	QTextDocument *doc = qobject_cast<QTextDocument*>(sender());
	DocWidget *docWidget = nullptr;
	for( int i = 0; i < ui->tabWidget->count(); ++i ) {
		DocWidget *w = static_cast<DocWidget*>(ui->tabWidget->widget(i));
		if( w != nullptr && w->m_editor != nullptr && w->m_editor->document() == doc ) { docWidget = w; break; }
	}
	if( docWidget == nullptr ) return;		//	タブ未追加の文書（DocWidget 生成中の通知）では、カレントタブを書き換えない

	QString title = docWidget->m_title;
	if( b ) title += " *";
	ui->tabWidget->setTabText(ui->tabWidget->indexOf(docWidget), title);
}
void MainWindow::onDiffPeerModificationChanged(bool b) {
	QTextDocument *doc = qobject_cast<QTextDocument*>(sender());
	DocWidget *docWidget = nullptr;
	if( doc != nullptr ) {
		for( int i = 0; i < ui->tabWidget->count(); ++i ) {
			DocWidget *w = static_cast<DocWidget*>(ui->tabWidget->widget(i));
			if( w != nullptr && w->m_diffview != nullptr && w->m_diffview->document() == doc ) { docWidget = w; break; }
		}
	} else {
		docWidget = getCurDocWidget();
	}
	if (docWidget == nullptr || docWidget->m_diffviewLabel == nullptr) return;
	QString title = docWidget->m_diffPeerTitle;
	if( b ) title += " *";
	docWidget->m_diffviewLabel->setText(title);
}
//void MainWindow::onSrcCursorPosChanged() {
//}
void MainWindow::syncEditorToPreviewCursor() {
	DocWidget *docWidget = getCurDocWidget();
	if (docWidget == nullptr) return;
	if( docWidget->m_diffMode ) return;
	docWidget->m_editor->syncPreviewCursorFromEditor();
}
void MainWindow::syncEditorPreviewScroll() {
	DocWidget *docWidget = getCurDocWidget();
	if (docWidget == nullptr) return;
	if( docWidget->m_diffMode ) return;
	QRect srcRect = docWidget->m_editor->cursorRect();
    int srcCursorY = srcRect.y(); // ビューポート上端からの相対座標
    int srcViewHeight = docWidget->m_editor->viewport()->height();
    double ratio = (srcViewHeight > 0) ? (double)srcCursorY / srcViewHeight : 0.0;
    //
    QRect dstRect = docWidget->m_preview->cursorRect(); 
    int dstCursorY = dstRect.y(); // 現在のビューポート上端からの相対Y
    int dstViewHeight = docWidget->m_preview->viewport()->height();
    int targetYInView = dstViewHeight * ratio;
    int currentScroll = docWidget->m_preview->verticalScrollBar()->value();
    int diff = dstCursorY - targetYInView;
    if( abs(diff) >= 16 )
	    docWidget->m_preview->verticalScrollBar()->setValue(currentScroll + diff);	//	スクロール
}
void MainWindow::onMDTextChanged() {
	//qDebug() << "MainWindow::onMDTextChanged()";

	if( m_ignore_changed ) return;
	QScopedValueRollback<bool> guard(m_ignore_changed, true);

	MarkdownEditor *senderEd = qobject_cast<MarkdownEditor*>(sender());
	DocWidget *docWidget = nullptr;
	if( senderEd != nullptr ) {
		for( int i = 0; i < ui->tabWidget->count(); ++i ) {
			DocWidget *w = static_cast<DocWidget*>(ui->tabWidget->widget(i));
			if( w != nullptr && w->m_editor == senderEd ) { docWidget = w; break; }
		}
	} else {
		docWidget = getCurDocWidget();
	}
	if( docWidget == nullptr || docWidget->m_editor == nullptr ) return;
	//qDebug() << "docWidget = " << docWidget;
	MarkdownEditor *mdEditor = docWidget->m_editor;
	//m_plainText = mdEditor->toPlainText();
	//##if( docWidget->m_diffMode )
	//##	do_diff();
#if 1
#if INCREMENTAL_UPDATE
	if( !mdEditor->isComposing() && !docWidget->m_diffMode && is_opening_file() )
#else
	if( !mdEditor->isComposing() && !docWidget->m_diffMode )
#endif
	{
		int scrollPos = docWidget->m_preview->verticalScrollBar()->value();
		docWidget->m_editor->setProcessing(true);
		docWidget->m_preview->setMarkdown(mdEditor->document());
		docWidget->m_preview->verticalScrollBar()->setValue(scrollPos);
		docWidget->m_editor->setProcessing(false);
		docWidget->m_editor->syncPreviewCursorFromEditor();
		//syncPreviewCursorWithEditor();
	}
#else
	auto &htmlComvertor = docWidget->m_htmlComvertor;
	htmlComvertor.convert(mdEditor->document());
#endif
#if 0
	const vector<char>& blockType = htmlComvertor.getBlockType();
	QTextCursor cursor(mdEditor->document()); 
	QTextCharFormat fmt_darkred, fmt_black;
	fmt_darkred.setForeground(QColor("darkred"));
	fmt_black.setForeground(QColor("black"));
	QTextBlock block = mdEditor->document()->firstBlock();
	for(int ln = 0; block.isValid() && ln < blockType.size(); ++ln) {
		cursor.setPosition(block.position());
		cursor.select(QTextCursor::BlockUnderCursor);
		if( blockType[ln] == '#' ) {
			cursor.mergeCharFormat(fmt_darkred);
		} else {
			cursor.mergeCharFormat(fmt_black);
		}
		block = block.next();
	}
#endif
	if( docWidget == getCurDocWidget() )
		updatePreview();
	updateOutlineTree(docWidget);
#if 0
	if( !m_opening_file ) {
		DocWidget *docWidget = getCurDocWidget();
		if( docWidget == nullptr ) return;
		docWidget->setModified(true);
		ui->tabWidget->setTabText(ui->tabWidget->currentIndex(), docWidget->m_title + " *");
	}
#endif
	if( docWidget->m_diffMode && !m_doing_diff && docWidget == getCurDocWidget() ) {
		m_diffTimer->start(1000); 
	}
}
void MainWindow::onMdEditTabPressed() {
	onAction_Indent();
}
void MainWindow::onMdEditEscPressed() {
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QTextCursor cursor = docWidget->m_preview->textCursor();
	if( cursor.hasSelection() ) {
		cursor.setPosition(cursor.position()); // 現在位置にセットし直すことで選択が消える
		docWidget->m_preview->setTextCursor(cursor);
	}
	ui->action_KeisenMode->setChecked(false);
}
void MainWindow::onMdEditCurPosChanged() {
#if 1
	//	ステータスバーにカーソル行・カラム位置表示
	MarkdownEditor *editor = qobject_cast<MarkdownEditor*>(sender());
	if( editor == nullptr ) return;
	DocWidget *cur = getCurDocWidget();
	if( cur == nullptr || (editor != cur->m_editor && editor != cur->m_diffview) ) return;
	QTextCursor cursor = editor->textCursor();
	int clmn = cursor.position() - cursor.block().position();
	m_lcLabel->setText(QString("%1:%2").arg(cursor.blockNumber()+1).arg(clmn+1));
#else
	qDebug() << "MainWindow::onMdEditCurPosChanged()";
	MarkdownEditor *mdEditor = (MarkdownEditor*)sender();
	QTextCursor cursor = mdEditor->textCursor();
	int bnum = cursor.blockNumber();
	
	//QString mess = QString("cursor.blockNumber = %1").arg(bnum);
	//mess += QString(", preview.blockNumber() = %1").arg(cursor.blockNumber());
	//statusBar()->showMessage(mess);
	int clmn = cursor.position() - cursor.block().position();
	m_lcLabel->setText(QString("%1:%2").arg(cursor.blockNumber()+1).arg(clmn+1));
	DocWidget *docWidget = getCurDocWidget();
	const auto v = docWidget->m_htmlComvertor.getBlockNumTohtmlLineNum();
	if( cursor.blockNumber() < v.size() ) {
		QString mess = QString("html line = %1").arg(v[cursor.blockNumber()]);
		statusBar()->showMessage(mess);
	}
#endif
}
//	パスワードの SHA-256 ハッシュを返す
static const QString &authPasswordHash() {
	static const QString PASSWORD_HASH = QStringLiteral("acf1983a74876e026faca476a03b7fc21dd85ce24aad212a1b7672602de9b776");		//	done: 正規パスワードのハッシュ
	return PASSWORD_HASH;
}
static QString hashAuthPassword(const QString& password) {
	return QString::fromLatin1(QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha256).toHex());
}
//	入力された平文パスワードが正規パスワードと一致するか照合する
bool checkAuthPassword(const QString& password) {
	return hashAuthPassword(password) == authPasswordHash();
}
//	設定ファイルに保存された値（ハッシュ値、または旧版の平文）が正規かを照合する
static bool checkStoredAuthPassword(const QString& stored) {
	return stored == authPasswordHash() || hashAuthPassword(stored) == authPasswordHash();
}

void MainWindow::onAction_UserAuth() {
	//qDebug() << "MainWindow::onAction_UserAuth()";
	int prevUserType = g.m_userType;
	bool authenticated = g.m_userType == UT_COMMERCIAL && checkStoredAuthPassword(g.m_authPassword);
	UserAuthDialog dlg(this, authenticated);
	if( dlg.exec() != QDialog::Accepted ) return;
	if( g.m_userType == UT_COMMERCIAL ) {
		//	商用ユーザの場合はパスワード照合（既に認証済みで未変更または空欄OKの場合は維持）
		if( authenticated && (dlg.isAuthenticated() || dlg.password().isEmpty()) ) {
			g.m_authPassword = authPasswordHash();
		} else if( !checkAuthPassword(dlg.password()) ) {
			QMessageBox::warning(this, tr("User Authentication"), tr("Incorrect password."));
			g.m_userType = prevUserType;		//	認証失敗時は種別を元に戻す
			return;
		} else {
			g.m_authPassword = hashAuthPassword(dlg.password());		//	認証成功時はハッシュ値のみ保持・保存
			g.m_authPasswordLen = dlg.password().size();
			QMessageBox::information(this, tr("User Authentication"), tr("You have been authenticated as a legitimate user."));
		}
	}
	save_settings();		//	設定を全て保存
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
//---------------------------------------------------------------------
void MainWindow::onAction_SlideShow() {
	//##qDebug() << "MainWindow::onAction_SlideShow()";
	DocWidget *docWidget = getCurDocWidget();
	if( docWidget == nullptr ) return;
	QStringList lst;
	QTextDocument *doc = docWidget->m_editor->document();
	static QRegularExpression re("^#{1,2}[^#]");
	for(QTextBlock block = doc->firstBlock(); block.isValid(); block = block.next()) {
		QString buf = block.text().trimmed();
		QRegularExpressionMatch match = re.match(buf);
		if (match.hasMatch()) {
			int matchLength = match.capturedLength(); 
			//lst.push_back(buf.mid(matchLength).trimmed());
			lst.push_back(buf.trimmed());
		}
	}
	SlideShow *ss = new SlideShow(this);
	ss->setAttribute(Qt::WA_DeleteOnClose);		//	close時にメモリクリア
	ss->startPresentation();
}
