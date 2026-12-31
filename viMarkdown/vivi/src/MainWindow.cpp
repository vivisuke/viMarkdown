#include "MainWindow.h"
#include "VTextEdit.h"
#include "ver.h"

#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QSaveFile>
#include <QSettings>
#include <QStatusBar>
#include <QStringConverter>
#include <QStringDecoder>
#include <QTabWidget>
#include <QTextStream>
#include <QToolButton>
#include <optional>
#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {
constexpr const char *PROP_FILE_PATH = "filePath";
constexpr const char *PROP_BASE_TITLE = "baseTitle";
constexpr const char *PROP_ENCODING = "encoding";
constexpr const char *PROP_WITH_BOM = "withBOM";
constexpr const char *PROP_USE_CRLF = "useCRLF";
constexpr int kEncodingEucJp = 10001;
constexpr int N_RECENT_FILES = 10 + 26;
const QStringView KEY_RECENT_FILES(u"recentFilePaths");
const QStringView KEY_WINDOW_GEOMETRY(u"window/geometry");
const QStringView KEY_WINDOW_STATE(u"window/state");

bool isValidUtf8Bytes(const QByteArray &data)
{
    const auto *p = reinterpret_cast<const unsigned char *>(data.constData());
    const qsizetype n = data.size();
    qsizetype i = 0;
    while (i < n) {
        const unsigned char c = p[i];
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= n || (p[i + 1] & 0xC0) != 0x80 || c < 0xC2)
                return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= n || (p[i + 1] & 0xC0) != 0x80 || (p[i + 2] & 0xC0) != 0x80)
                return false;
            if (c == 0xE0 && p[i + 1] < 0xA0) return false;
            if (c == 0xED && p[i + 1] >= 0xA0) return false;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= n || (p[i + 1] & 0xC0) != 0x80 || (p[i + 2] & 0xC0) != 0x80 || (p[i + 3] & 0xC0) != 0x80)
                return false;
            if (c == 0xF0 && p[i + 1] < 0x90) return false;
            if (c > 0xF4 || (c == 0xF4 && p[i + 1] >= 0x90)) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

bool detectPreferEucJpOverSjis(const QByteArray &data)
{
    const auto *p = reinterpret_cast<const unsigned char *>(data.constData());
    const qsizetype sampleLen = qMin<qsizetype>(data.size(), 65536);
    int eucOk = 0, eucErr = 0;
    int sjisOk = 0, sjisErr = 0;

    for (qsizetype i = 0; i < sampleLen; ) {
        const unsigned char b1 = p[i];
        if (b1 < 0x80) { ++i; continue; }
        if (b1 == 0x8E) {
            if (i + 1 >= sampleLen) break;
            if (p[i + 1] >= 0xA1 && p[i + 1] <= 0xDF) { ++eucOk; i += 2; }
            else { ++eucErr; ++i; }
        } else if (b1 == 0x8F) {
            if (i + 2 >= sampleLen) break;
            if (p[i + 1] >= 0xA1 && p[i + 1] <= 0xFE && p[i + 2] >= 0xA1 && p[i + 2] <= 0xFE) { ++eucOk; i += 3; }
            else { ++eucErr; ++i; }
        } else if (b1 >= 0xA1 && b1 <= 0xFE) {
            if (i + 1 >= sampleLen) break;
            if (p[i + 1] >= 0xA1 && p[i + 1] <= 0xFE) { ++eucOk; i += 2; }
            else { ++eucErr; ++i; }
        } else {
            ++eucErr;
            ++i;
        }
    }
    for (qsizetype i = 0; i < sampleLen; ) {
        const unsigned char b1 = p[i];
        if (b1 < 0x80) { ++i; continue; }
        if (b1 >= 0xA1 && b1 <= 0xDF) { ++sjisOk; ++i; continue; }
        if ((b1 >= 0x81 && b1 <= 0x9F) || (b1 >= 0xE0 && b1 <= 0xFC)) {
            if (i + 1 >= sampleLen) break;
            const unsigned char b2 = p[i + 1];
            if ((b2 >= 0x40 && b2 <= 0x7E) || (b2 >= 0x80 && b2 <= 0xFC)) { ++sjisOk; i += 2; }
            else { ++sjisErr; ++i; }
        } else {
            ++sjisErr;
            ++i;
        }
    }
    if (eucOk == 0) return false;
    if (eucErr == 0 && sjisErr > 0) return true;
    if (sjisErr == 0 && eucErr > 0) return false;
    return eucErr < sjisErr;
}

#ifdef Q_OS_WIN
QString decodeWinCodePage(UINT cp, const QByteArray &data, bool &ok)
{
    ok = true;
    if (data.isEmpty())
        return QString();
    const int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, data.constData(), static_cast<int>(data.size()), nullptr, 0);
    if (n > 0) {
        QString out(n, Qt::Uninitialized);
        MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, data.constData(), static_cast<int>(data.size()),
                            reinterpret_cast<wchar_t *>(out.data()), n);
        return out;
    }
    ok = false;
    const int n2 = MultiByteToWideChar(cp, 0, data.constData(), static_cast<int>(data.size()), nullptr, 0);
    if (n2 <= 0)
        return QString::fromLatin1(data);
    QString out(n2, Qt::Uninitialized);
    MultiByteToWideChar(cp, 0, data.constData(), static_cast<int>(data.size()),
                        reinterpret_cast<wchar_t *>(out.data()), n2);
    return out;
}

QByteArray encodeWinCodePage(UINT cp, const QString &text, bool &ok, bool *outLossy = nullptr)
{
    ok = true;
    if (outLossy)
        *outLossy = false;
    if (text.isEmpty())
        return QByteArray();
    const wchar_t *wptr = reinterpret_cast<const wchar_t *>(text.utf16());
    const int wlen = static_cast<int>(text.size());
    BOOL usedDef = FALSE;
    const DWORD flags = (cp == 932u) ? WC_NO_BEST_FIT_CHARS : 0;
    BOOL *pUsedDef = (cp == 932u) ? &usedDef : nullptr;
    const int n = WideCharToMultiByte(cp, flags, wptr, wlen, nullptr, 0, nullptr, pUsedDef);
    if (n <= 0) {
        ok = false;
        return QByteArray();
    }
    QByteArray out(n, Qt::Uninitialized);
    const int n2 = WideCharToMultiByte(cp, flags, wptr, wlen, out.data(), n, nullptr, pUsedDef);
    if (n2 <= 0) {
        ok = false;
        return QByteArray();
    }
    if (outLossy) {
        if (usedDef) {
            *outLossy = true;
        } else if (cp == 20932u) {
            bool rtOk = true;
            const QString rt = decodeWinCodePage(cp, out, rtOk);
            if (!rtOk || rt != text)
                *outLossy = true;
        }
    }
    return out;
}
#endif

bool readTextFileWithMeta(const QString &filePath, QString &outText, int &outEncoding,
                          bool &outWithBOM, bool &outUseCRLF, QString &outError, bool *outDecodeError = nullptr)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        outError = file.errorString();
        return false;
    }
    const QByteArray raw = file.readAll();
    file.close();

    outWithBOM = false;
    outEncoding = static_cast<int>(QStringConverter::Utf8);
    if (outDecodeError)
        *outDecodeError = false;

    std::optional<QStringConverter::Encoding> bomEnc;
    if (raw.size() >= 3
        && static_cast<unsigned char>(raw[0]) == 0xEF
        && static_cast<unsigned char>(raw[1]) == 0xBB
        && static_cast<unsigned char>(raw[2]) == 0xBF)
    {
        bomEnc = QStringConverter::Utf8;
    } else if (raw.size() >= 4
        && static_cast<unsigned char>(raw[0]) == 0xFF
        && static_cast<unsigned char>(raw[1]) == 0xFE
        && static_cast<unsigned char>(raw[2]) == 0x00
        && static_cast<unsigned char>(raw[3]) == 0x00)
    {
        bomEnc = QStringConverter::Utf32LE;
    } else if (raw.size() >= 4
        && static_cast<unsigned char>(raw[0]) == 0x00
        && static_cast<unsigned char>(raw[1]) == 0x00
        && static_cast<unsigned char>(raw[2]) == 0xFE
        && static_cast<unsigned char>(raw[3]) == 0xFF)
    {
        bomEnc = QStringConverter::Utf32BE;
    } else if (raw.size() >= 2
        && static_cast<unsigned char>(raw[0]) == 0xFF
        && static_cast<unsigned char>(raw[1]) == 0xFE)
    {
        bomEnc = QStringConverter::Utf16LE;
    } else if (raw.size() >= 2
        && static_cast<unsigned char>(raw[0]) == 0xFE
        && static_cast<unsigned char>(raw[1]) == 0xFF)
    {
        bomEnc = QStringConverter::Utf16BE;
    }

    if (bomEnc.has_value()) {
        outEncoding = static_cast<int>(*bomEnc);
        outWithBOM = true;
        QStringDecoder dec(*bomEnc);
        outText = dec.decode(raw);
        if (outDecodeError && dec.hasError())
            *outDecodeError = true;
    } else if (isValidUtf8Bytes(raw)) {
        outEncoding = static_cast<int>(QStringConverter::Utf8);
        QStringDecoder dec(QStringConverter::Utf8);
        outText = dec.decode(raw);
    } else {
        const bool preferEuc = detectPreferEucJpOverSjis(raw);
#ifdef Q_OS_WIN
        if (preferEuc) {
            bool ok = true;
            outText = decodeWinCodePage(20932u, raw, ok);
            if (ok) {
                outEncoding = kEncodingEucJp;
            } else {
                bool sjisOk = true;
                QString sjisText = decodeWinCodePage(932u, raw, sjisOk);
                if (sjisOk) {
                    outText = std::move(sjisText);
                    outEncoding = static_cast<int>(QStringConverter::System);
                } else {
                    outEncoding = kEncodingEucJp;
                    if (outDecodeError) *outDecodeError = true;
                }
            }
        } else {
            bool sjisOk = true;
            outText = decodeWinCodePage(932u, raw, sjisOk);
            outEncoding = static_cast<int>(QStringConverter::System);
            if (!sjisOk) {
                bool eucOk = true;
                QString eucText = decodeWinCodePage(20932u, raw, eucOk);
                if (eucOk) {
                    outText = std::move(eucText);
                    outEncoding = kEncodingEucJp;
                } else if (outDecodeError) {
                    *outDecodeError = true;
                }
            }
        }
#else
        outEncoding = static_cast<int>(QStringConverter::System);
        QStringDecoder dec(QStringConverter::System);
        outText = dec.decode(raw);
        if (outDecodeError && dec.hasError())
            *outDecodeError = true;
#endif
    }

#ifdef Q_OS_WIN
    constexpr bool kDefaultUseCRLF = true;
#else
    constexpr bool kDefaultUseCRLF = false;
#endif
    if (outText.contains(QStringLiteral("\r\n")))
        outUseCRLF = true;
    else if (outText.contains(QChar('\n')))
        outUseCRLF = false;
    else
        outUseCRLF = kDefaultUseCRLF;
    outText.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    outText.replace(QChar('\r'), QChar('\n'));
    return true;
}
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindowClass())
{
    ui->setupUi(this);
    setWindowTitle(QStringLiteral("ViVi " VER_STR));
    if (ui->plainTextEdit) {
        ui->plainTextEdit->setReadOnly(true);
        ui->plainTextEdit->setFont(QFont(QStringLiteral("Courier New"), 10));
    }

    {
        QSettings settings;
        m_editorFontFamily = settings.value(QStringLiteral("editorFontFamily")).toString();
        m_editorFontSize = qBound(3, settings.value(QStringLiteral("editorFontSize"), 10).toInt(), 64);
    }

    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setTabsClosable(true);
    m_tabWidget->setMovable(true);
    m_tabWidget->setDocumentMode(true);
    setCentralWidget(m_tabWidget);

    connect(m_tabWidget, &QTabWidget::tabCloseRequested, this, &MainWindow::onTabCloseRequested);
    connect(m_tabWidget, &QTabWidget::currentChanged, this, [this](int) {
        updateUndoRedoEnabled();
        updateEncodingCombo();
    });
    connect(ui->action_New, &QAction::triggered, this, &MainWindow::onNewWindow);
    connect(ui->action_NewTab, &QAction::triggered, this, &MainWindow::onNewTab);
    connect(ui->action_Open, &QAction::triggered, this, &MainWindow::onOpen);
    connect(ui->action_Save, &QAction::triggered, this, &MainWindow::onSave);
    connect(ui->action_Close, &QAction::triggered, this, &MainWindow::onClose);
    connect(ui->action_Exit, &QAction::triggered, this, &QWidget::close);
    connect(ui->menu_RecentFiles, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_RecentFiles);
    {
        auto *recentFilesBtn = new QToolButton(ui->mainToolBar);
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
        syncRecentBtnSize(ui->mainToolBar->orientation());
        connect(ui->mainToolBar, &QToolBar::orientationChanged, recentFilesBtn, syncRecentBtnSize);
        connect(recentFilesBtn, &QToolButton::clicked, this, [this, recentFilesBtn]() {
            if (!ui || !ui->menu_RecentFiles)
                return;
            const QPoint pos = (ui->mainToolBar->orientation() == Qt::Vertical)
                ? recentFilesBtn->mapToGlobal(QPoint(recentFilesBtn->width(), 0))
                : recentFilesBtn->mapToGlobal(QPoint(0, recentFilesBtn->height()));
            ui->menu_RecentFiles->exec(pos);
        });
        ui->mainToolBar->insertWidget(ui->action_Save, recentFilesBtn);
    }
    connect(ui->action_Undo, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = currentTextEdit())
            edit->undo();
        updateUndoRedoEnabled();
    });
    connect(ui->action_Redo, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = currentTextEdit())
            edit->redo();
        updateUndoRedoEnabled();
    });
    connect(ui->action_Cut, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = currentTextEdit())
            edit->cut();
    });
    connect(ui->action_Copy, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = currentTextEdit())
            edit->copy();
    });
    connect(ui->action_Paste, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = currentTextEdit())
            edit->paste();
    });
    if (ui->outputBar && ui->menu_View) {
        QAction *outputAct = ui->outputBar->toggleViewAction();
        outputAct->setText(tr("&OutputBar"));
        ui->menu_View->addAction(outputAct);
    }
    connect(ui->action_ViCheatSheet, &QAction::triggered, this, [this]() {
        do_output(ViEngine::cheatSheet());
    });
    connect(ui->action_AboutVivi, &QAction::triggered, this, &MainWindow::onAbout);

    setupEncodingCombo();

    {
        QSettings settings;
        const QByteArray geom = settings.value(KEY_WINDOW_GEOMETRY).toByteArray();
        if (!geom.isEmpty())
            restoreGeometry(geom);
        const QByteArray state = settings.value(KEY_WINDOW_STATE).toByteArray();
        if (!state.isEmpty())
            restoreState(state);
    }

    if (VTextEdit *edit = addEditorTab())
        edit->setFocus();
    updateUndoRedoEnabled();
    updateEncodingCombo();
}

MainWindow::~MainWindow()
{
    delete ui;
}

void MainWindow::do_output(const QString &txt)
{
    if (!ui || !ui->plainTextEdit)
        return;
    ui->plainTextEdit->appendPlainText(txt);
    if (ui->outputBar && ui->outputBar->isHidden())
        ui->outputBar->show();
}

VTextEdit *MainWindow::addEditorTab(const QString &title, const QString &filePath)
{
    if (!m_tabWidget)
        return nullptr;

    auto *edit = new VTextEdit(m_tabWidget);
    {
        QFont f = edit->font();
        if (!m_editorFontFamily.isEmpty())
            f.setFamily(m_editorFontFamily);
        f.setPointSize(m_editorFontSize);
        edit->setEditorFont(f);
    }
    edit->viEngine()->setCallbacks({
        [this](const QString &msg) { statusBar()->showMessage(msg, 5000); },
        nullptr,
        [this](bool force) {
            if (!m_tabWidget) return;
            const int ix = m_tabWidget->currentIndex();
            if (force) closeTabForce(ix);
            else onTabCloseRequested(ix);
        },
        [this]() { return m_tabWidget ? saveTab(m_tabWidget->currentIndex()) : false; },
        nullptr,
        [this](int delta, int absIdx) {
            if (!m_tabWidget || m_tabWidget->count() == 0)
                return;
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
        [this, edit](const QString &rawPath) {
            const QString trimmed = rawPath.trimmed();
            if (trimmed.isEmpty()) return;
            const QString curFp = edit ? edit->property(PROP_FILE_PATH).toString() : QString();
            const QString baseDir = !curFp.isEmpty()
                ? QFileInfo(curFp).absolutePath()
                : (!m_lastDir.isEmpty() ? m_lastDir : QDir::currentPath());
            const QString cand = QFileInfo(trimmed).isAbsolute()
                ? QDir::cleanPath(trimmed)
                : QDir::cleanPath(QDir(baseDir).filePath(trimmed));
            if (QFileInfo::exists(cand) && QFileInfo(cand).isFile())
                openFile(cand);
            else
                statusBar()->showMessage(tr("File not found: %1").arg(trimmed), 4000);
        },
        [this](const QString &pending) {
            if (!pending.isEmpty()) {
                m_lastViPendingCmd = pending;
                statusBar()->showMessage(pending);
            } else {
                if (!m_lastViPendingCmd.isEmpty() && statusBar()->currentMessage() == m_lastViPendingCmd)
                    statusBar()->clearMessage();
                m_lastViPendingCmd.clear();
            }
        }
    });

    edit->setTextChangedCallback([this, edit]() {
        updateTabTitle(edit);
        updateUndoRedoEnabled();
    });
    edit->setFontSizeChangeCallback([this](int delta) {
        const int newSize = qBound(3, m_editorFontSize + delta, 64);
        if (newSize != m_editorFontSize) {
            applyEditorFont(m_editorFontFamily, newSize);
            QSettings settings;
            settings.setValue(QStringLiteral("editorFontSize"), m_editorFontSize);
        }
        statusBar()->showMessage(tr("Editor Font Size: %1 pt").arg(m_editorFontSize), 5000);
    });

    if (!filePath.isEmpty())
        edit->setProperty(PROP_FILE_PATH, filePath);

    const QString tabTitle = title.isEmpty()
        ? QStringLiteral("Untitled-%1").arg(++m_tabNumber)
        : title;
    edit->setProperty(PROP_BASE_TITLE, tabTitle);
    const int idx = m_tabWidget->addTab(edit, tabTitle);
    if (!filePath.isEmpty())
        m_tabWidget->setTabToolTip(idx, filePath);
    m_tabWidget->setCurrentIndex(idx);
    return edit;
}

void MainWindow::updateTabTitle(VTextEdit *edit)
{
    if (!m_tabWidget || !edit)
        return;
    const int idx = m_tabWidget->indexOf(edit);
    if (idx < 0)
        return;
    const QString fp = edit->property(PROP_FILE_PATH).toString();
    QString baseTitle = !fp.isEmpty()
        ? QFileInfo(fp).fileName()
        : edit->property(PROP_BASE_TITLE).toString();
    if (baseTitle.isEmpty())
        baseTitle = QStringLiteral("Untitled");
    if (edit->document()->isModified())
        baseTitle += QStringLiteral(" *");
    m_tabWidget->setTabText(idx, baseTitle);
}

void MainWindow::updateUndoRedoEnabled()
{
    VTextEdit *edit = currentTextEdit();
    TextDocument *doc = edit ? edit->document() : nullptr;
    ui->action_Undo->setEnabled(doc && doc->canUndo());
    ui->action_Redo->setEnabled(doc && doc->canRedo());
}

void MainWindow::setupEncodingCombo()
{
    m_encodingCombo = new QComboBox(this);
    m_encodingCombo->setFrame(false);
    m_encodingCombo->setFocusPolicy(Qt::NoFocus);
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

    m_eolCombo = new QComboBox(this);
    m_eolCombo->setFrame(false);
    m_eolCombo->setFocusPolicy(Qt::NoFocus);
    m_eolCombo->addItem(QStringLiteral("CRLF"), true);
    m_eolCombo->addItem(QStringLiteral("LF"),   false);
    statusBar()->addPermanentWidget(m_eolCombo);
    connect(m_eolCombo, &QComboBox::activated, this, &MainWindow::onEolChanged);
}

void MainWindow::updateEncodingCombo()
{
    VTextEdit *edit = currentTextEdit();
    if (m_encodingCombo) {
        m_encodingCombo->setEnabled(edit != nullptr);
        if (edit) {
            const int encoding = edit->property(PROP_ENCODING).isValid()
                ? edit->property(PROP_ENCODING).toInt()
                : static_cast<int>(QStringConverter::Utf8);
            const bool withBOM = edit->property(PROP_WITH_BOM).isValid()
                ? edit->property(PROP_WITH_BOM).toBool()
                : false;
            const int data = encoding * 2 + (withBOM ? 1 : 0);
            int ix = m_encodingCombo->findData(data);
            if (ix < 0)
                ix = 0;
            const QSignalBlocker sb(m_encodingCombo);
            m_encodingCombo->setCurrentIndex(ix);
        }
    }
    if (m_eolCombo) {
        m_eolCombo->setEnabled(edit != nullptr);
        if (edit) {
#ifdef Q_OS_WIN
            constexpr bool kDefaultUseCRLF = true;
#else
            constexpr bool kDefaultUseCRLF = false;
#endif
            const bool useCRLF = edit->property(PROP_USE_CRLF).isValid()
                ? edit->property(PROP_USE_CRLF).toBool()
                : kDefaultUseCRLF;
            int ix = m_eolCombo->findData(useCRLF);
            if (ix < 0)
                ix = 0;
            const QSignalBlocker sb(m_eolCombo);
            m_eolCombo->setCurrentIndex(ix);
        }
    }
}

void MainWindow::onEncodingChanged(int ix)
{
    if (!m_encodingCombo)
        return;
    VTextEdit *edit = currentTextEdit();
    if (!edit)
        return;
    const int data = m_encodingCombo->itemData(ix).toInt();
    const int encoding = data / 2;
    const bool withBOM = (data & 1) != 0;
    edit->setProperty(PROP_ENCODING, encoding);
    edit->setProperty(PROP_WITH_BOM, withBOM);
}

void MainWindow::onEolChanged(int ix)
{
    if (!m_eolCombo)
        return;
    VTextEdit *edit = currentTextEdit();
    if (!edit)
        return;
    edit->setProperty(PROP_USE_CRLF, m_eolCombo->itemData(ix).toBool());
}

void MainWindow::applyEditorFont(const QString &family, int pointSize)
{
    m_editorFontFamily = family;
    m_editorFontSize = qBound(3, pointSize, 64);
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (VTextEdit *ed = textEditAt(i)) {
            QFont f = ed->font();
            if (!m_editorFontFamily.isEmpty())
                f.setFamily(m_editorFontFamily);
            f.setPointSize(m_editorFontSize);
            ed->setEditorFont(f);
        }
    }
}

VTextEdit *MainWindow::textEditAt(int index) const
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return nullptr;
    return dynamic_cast<VTextEdit *>(m_tabWidget->widget(index));
}

VTextEdit *MainWindow::currentTextEdit() const
{
    return m_tabWidget ? textEditAt(m_tabWidget->currentIndex()) : nullptr;
}

int MainWindow::findTabByFilePath(const QString &cleanPath) const
{
    if (!m_tabWidget || cleanPath.isEmpty())
        return -1;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (VTextEdit *ed = textEditAt(i)) {
            const QString fp = ed->property(PROP_FILE_PATH).toString();
#ifdef Q_OS_WIN
            if (fp.compare(cleanPath, Qt::CaseInsensitive) == 0)
                return i;
#else
            if (fp == cleanPath)
                return i;
#endif
        }
    }
    return -1;
}

bool MainWindow::openFile(const QString &filePath)
{
    if (filePath.isEmpty() || !m_tabWidget)
        return false;
    const QString cleanPath = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
    const int existing = findTabByFilePath(cleanPath);
    if (existing >= 0) {
        m_tabWidget->setCurrentIndex(existing);
        if (VTextEdit *ed = textEditAt(existing))
            ed->setFocus();
        return true;
    }

    QString text;
    int encoding = static_cast<int>(QStringConverter::Utf8);
    bool withBOM = false;
    bool useCRLF = false;
    QString errMsg;
    bool decodeErr = false;
    if (!readTextFileWithMeta(cleanPath, text, encoding, withBOM, useCRLF, errMsg, &decodeErr)) {
        QMessageBox::warning(this, tr("Open Error"),
            tr("Could not open file:\n%1\n\n%2").arg(cleanPath, errMsg));
        return false;
    }

    m_lastDir = QFileInfo(cleanPath).absolutePath();
    const QString fileName = QFileInfo(cleanPath).fileName();

    VTextEdit *targetEdit = nullptr;
    int targetIdx = -1;
    if (VTextEdit *cur = currentTextEdit()) {
        const bool isUntitledEmpty = cur->property(PROP_FILE_PATH).toString().isEmpty()
            && !cur->document()->isModified()
            && cur->document()->characterCount() == 0;
        if (isUntitledEmpty) {
            targetEdit = cur;
            targetIdx = m_tabWidget->currentIndex();
            m_tabWidget->setTabText(targetIdx, fileName);
            m_tabWidget->setTabToolTip(targetIdx, cleanPath);
        }
    }
    if (!targetEdit) {
        targetEdit = addEditorTab(fileName, cleanPath);
        targetIdx = m_tabWidget->currentIndex();
    }
    if (!targetEdit)
        return false;

    targetEdit->setProperty(PROP_FILE_PATH, cleanPath);
    targetEdit->setProperty(PROP_BASE_TITLE, fileName);
    targetEdit->setProperty(PROP_ENCODING, encoding);
    targetEdit->setProperty(PROP_WITH_BOM, withBOM);
    targetEdit->setProperty(PROP_USE_CRLF, useCRLF);
    targetEdit->setPlainText(text);
    targetEdit->onSaved();
    updateTabTitle(targetEdit);
    updateUndoRedoEnabled();
    updateEncodingCombo();
    addToRecentFiles(cleanPath);
    targetEdit->setFocus();

    if (decodeErr)
        statusBar()->showMessage(tr("Opened (with encoding errors): %1").arg(cleanPath), 5000);
    else
        statusBar()->showMessage(tr("Opened: %1").arg(cleanPath), 3000);
    return true;
}

void MainWindow::onNewWindow()
{
    auto *w = new MainWindow();
    w->setAttribute(Qt::WA_DeleteOnClose, true);
    w->move(pos() + QPoint(24, 24));
    w->show();
}

void MainWindow::onNewTab()
{
    if (VTextEdit *edit = addEditorTab())
        edit->setFocus();
}

void MainWindow::onOpen()
{
    const QString dir = m_lastDir.isEmpty() ? QDir::currentPath() : m_lastDir;
    const QStringList paths = QFileDialog::getOpenFileNames(
        this,
        tr("Open File"),
        dir,
        tr("All Files (*);;Text Files (*.txt);;Markdown Files (*.md *.markdown);;C/C++ Files (*.h *.hpp *.c *.cpp)"));
    for (const QString &p : paths)
        openFile(p);
}

bool MainWindow::saveTab(int index, const QString &explicitPath)
{
    VTextEdit *edit = textEditAt(index);
    if (!edit || !m_tabWidget)
        return false;

    const QString oldPath = edit->property(PROP_FILE_PATH).toString();
    QString filePath = explicitPath.isEmpty()
        ? oldPath
        : explicitPath;
    const bool isNewPath = !explicitPath.isEmpty() || filePath.isEmpty();
    if (filePath.isEmpty()) {
        const QString dir = m_lastDir.isEmpty() ? QDir::currentPath() : m_lastDir;
        filePath = QFileDialog::getSaveFileName(
            this,
            tr("Save File"),
            dir,
            tr("All Files (*);;Text Files (*.txt);;Markdown Files (*.md *.markdown);;C/C++ Files (*.h *.hpp *.c *.cpp)"));
        if (filePath.isEmpty())
            return false;
    }
    filePath = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());

    const int encoding = edit->property(PROP_ENCODING).isValid()
        ? edit->property(PROP_ENCODING).toInt()
        : static_cast<int>(QStringConverter::Utf8);
    const bool withBOM = edit->property(PROP_WITH_BOM).isValid()
        ? edit->property(PROP_WITH_BOM).toBool()
        : false;
#ifdef Q_OS_WIN
    const bool defaultCRLF = true;
#else
    const bool defaultCRLF = false;
#endif
    const bool useCRLF = edit->property(PROP_USE_CRLF).isValid()
        ? edit->property(PROP_USE_CRLF).toBool()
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

    bool writeOk = true;
#ifdef Q_OS_WIN
    if (encoding == kEncodingEucJp || encoding == static_cast<int>(QStringConverter::System)) {
        const UINT cp = (encoding == kEncodingEucJp) ? 20932u : 932u;
        bool lossy = false;
        const QByteArray bytes = encodeWinCodePage(cp, outText, writeOk, &lossy);
        if (writeOk && lossy) {
            const QString encName = (encoding == kEncodingEucJp) ? QStringLiteral("EUC-JP") : QStringLiteral("Shift-JIS");
            const auto ans = QMessageBox::warning(this, tr("Encoding Warning"),
                tr("Some characters cannot be represented in %1 and will be replaced with '?'.\nContinue saving?").arg(encName),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (ans != QMessageBox::Yes) {
                file.cancelWriting();
                return false;
            }
        }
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
        if (out.status() != QTextStream::Ok)
            writeOk = false;
    }

    if (!writeOk || !file.commit()) {
        file.cancelWriting();
        QMessageBox::warning(this, tr("Save Error"),
            tr("Could not save file:\n%1\n\n%2").arg(filePath, file.errorString()));
        return false;
    }

    m_lastDir = QFileInfo(filePath).absolutePath();
    edit->setProperty(PROP_FILE_PATH, filePath);
    edit->setProperty(PROP_BASE_TITLE, QFileInfo(filePath).fileName());
    edit->setProperty(PROP_ENCODING, encoding);
    edit->setProperty(PROP_WITH_BOM, withBOM);
    edit->setProperty(PROP_USE_CRLF, useCRLF);
    edit->onSaved();
    m_tabWidget->setTabToolTip(index, filePath);
    updateTabTitle(edit);
    if (isNewPath)
        addToRecentFiles(filePath);
    statusBar()->showMessage(tr("Saved: %1").arg(filePath), 3000);
    return true;
}

bool MainWindow::maybeSaveTab(int index)
{
    VTextEdit *edit = textEditAt(index);
    if (!edit || !edit->document()->isModified())
        return true;
    m_tabWidget->setCurrentIndex(index);
    const QString fp = edit->property(PROP_FILE_PATH).toString();
    const QString name = !fp.isEmpty() ? QFileInfo(fp).fileName() : edit->property(PROP_BASE_TITLE).toString();
    const auto ret = QMessageBox::warning(
        this,
        tr("Unsaved Changes"),
        tr("'%1' has unsaved changes.\nDo you want to save your changes?").arg(name),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Save);
    if (ret == QMessageBox::Save)
        return saveTab(index);
    if (ret == QMessageBox::Cancel)
        return false;
    return true;
}

void MainWindow::closeTabForce(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return;
    QWidget *w = m_tabWidget->widget(index);
    m_tabWidget->removeTab(index);
    delete w;
    if (m_tabWidget->count() == 0) {
        if (VTextEdit *edit = addEditorTab())
            edit->setFocus();
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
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
    event->accept();
}

void MainWindow::onSave()
{
    if (m_tabWidget && m_tabWidget->currentIndex() >= 0)
        saveTab(m_tabWidget->currentIndex());
}

void MainWindow::onClose()
{
    if (m_tabWidget && m_tabWidget->currentIndex() >= 0)
        onTabCloseRequested(m_tabWidget->currentIndex());
}

void MainWindow::onTabCloseRequested(int index)
{
    if (!maybeSaveTab(index))
        return;
    closeTabForce(index);
}

void MainWindow::addToRecentFiles(const QString &fullPath)
{
    if (fullPath.isEmpty())
        return;
    const QString clean = QDir::cleanPath(fullPath);
    QSettings settings;
    QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
    int ix;
    while ((ix = recentFilePaths.indexOf(clean)) >= 0)
        recentFilePaths.removeAt(ix);
    recentFilePaths.push_front(clean);
    while (recentFilePaths.size() > N_RECENT_FILES)
        recentFilePaths.pop_back();
    settings.setValue(KEY_RECENT_FILES, recentFilePaths);
}

void MainWindow::onAboutToShow_RecentFiles()
{
    if (!ui || !ui->menu_RecentFiles)
        return;
    ui->menu_RecentFiles->clear();
    QSettings settings;
    const QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
    if (recentFilePaths.isEmpty()) {
        QAction *emptyAct = ui->menu_RecentFiles->addAction(tr("(Empty)"));
        emptyAct->setEnabled(false);
        return;
    }
    int k = 0;
    for (const QString &fullPathRaw : recentFilePaths) {
        QString key;
        if (++k <= 10)
            key = QString::number(k % 10);
        else
            key = QChar(u'A' + k - 11);
        const QString fullPath = QDir::cleanPath(fullPathRaw);
        QAction *act = ui->menu_RecentFiles->addAction(QStringLiteral("&%1 %2").arg(key, fullPath));
        connect(act, &QAction::triggered, this, [this, fullPath, fullPathRaw]() {
            if (!openFile(fullPath)) {
                QSettings s;
                QStringList list = s.value(KEY_RECENT_FILES).toStringList();
                list.removeAll(fullPath);
                list.removeAll(fullPathRaw);
                s.setValue(KEY_RECENT_FILES, list);
            }
        });
    }
}

void MainWindow::onAbout()
{
    QMessageBox::about(
        this,
        QStringLiteral("About ViVi"),
        QStringLiteral("<p><big><b>ViVi</b></big> ") + QStringLiteral(VER_STR) + QStringLiteral("</p>"
            "<p>The efficient visual editor"
            "<br>Copyright (C) 2026, 2027 by N.Tsuda"
            "<br>Powered by C++ and <a href=\"https://www.qt.io/\">Qt ")
            + QString::fromLatin1(qVersion()) + QStringLiteral("</a></p>"));
}
