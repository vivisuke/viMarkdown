#include "MainWindow.h"
#include "VTextEdit.h"
#include "diff.h"
#include "ver.h"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QSaveFile>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QStringConverter>
#include <QStringDecoder>
#include <QStyleHints>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <memory>
#include <optional>
#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shobjidl.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#endif

namespace {
constexpr int N_RECENT_FILES = 10 + 26;
const QStringView KEY_RECENT_FILES(u"recentFilePaths");
const QStringView KEY_RECENT_DIFF_FILES(u"recentDiffFilePaths");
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

struct WinEncEntry {
    DWORD itemId;
    int encoding;
    bool withBOM;
    const wchar_t *label;
};

QString getSaveFileNameWithMeta(
    QWidget *parent,
    const QString &title,
    const QString &initPath,
    int &ioEncoding,
    bool &ioWithBOM,
    bool &ioUseCRLF)
{
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool needCoUninit = (coHr == S_OK || coHr == S_FALSE);
    struct CoGuard {
        bool uninit;
        ~CoGuard() { if (uninit) CoUninitialize(); }
    } coGuard{needCoUninit};

    IFileSaveDialog *pfd = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd))) || !pfd) {
        return QFileDialog::getSaveFileName(
            parent, title, initPath,
            QObject::tr("All Files (*);;Text Files (*.txt);;Markdown Files (*.md *.markdown);;C/C++ Files (*.h *.hpp *.c *.cpp)"));
    }

    pfd->SetTitle(reinterpret_cast<LPCWSTR>(title.utf16()));

    DWORD opts = 0;
    if (SUCCEEDED(pfd->GetOptions(&opts)))
        pfd->SetOptions(opts | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);

    static const COMDLG_FILTERSPEC kFilters[] = {
        { L"All Files (*.*)",                    L"*.*" },
        { L"Text Files (*.txt)",                 L"*.txt" },
        { L"Markdown Files (*.md;*.markdown)",   L"*.md;*.markdown" },
        { L"C/C++ Files (*.h;*.hpp;*.c;*.cpp)",  L"*.h;*.hpp;*.c;*.cpp" },
    };
    pfd->SetFileTypes(static_cast<UINT>(std::size(kFilters)), kFilters);
    pfd->SetFileTypeIndex(1);

    if (!initPath.isEmpty()) {
        const QFileInfo fi(initPath);
        QString folderPath;
        QString fileName;
        if (fi.isDir()) {
            folderPath = fi.absoluteFilePath();
        } else {
            folderPath = fi.absolutePath();
            fileName = fi.fileName();
        }
        if (!folderPath.isEmpty()) {
            const QString nativeDir = QDir::toNativeSeparators(folderPath);
            IShellItem *pFolder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(nativeDir.utf16()), nullptr, IID_PPV_ARGS(&pFolder))) && pFolder) {
                pfd->SetFolder(pFolder);
                pFolder->Release();
            }
        }
        if (!fileName.isEmpty())
            pfd->SetFileName(reinterpret_cast<LPCWSTR>(fileName.utf16()));
    }

    const wchar_t *sysLabel = (GetACP() == 932) ? L"Shift-JIS" : L"System";
    const WinEncEntry encTable[] = {
        { 1, static_cast<int>(QStringConverter::Utf8),    false, L"UTF-8" },
        { 2, static_cast<int>(QStringConverter::Utf8),    true,  L"UTF-8 with BOM" },
        { 3, static_cast<int>(QStringConverter::Utf16LE), false, L"UTF-16 LE" },
        { 4, static_cast<int>(QStringConverter::Utf16LE), true,  L"UTF-16 LE with BOM" },
        { 5, static_cast<int>(QStringConverter::Utf16BE), false, L"UTF-16 BE" },
        { 6, static_cast<int>(QStringConverter::Utf16BE), true,  L"UTF-16 BE with BOM" },
        { 7, static_cast<int>(QStringConverter::System),  false, sysLabel },
        { 8, kEncodingEucJp,                              false, L"EUC-JP" },
    };

    constexpr DWORD kCtrlEncGroup = 1001;
    constexpr DWORD kCtrlEncCombo = 1002;
    constexpr DWORD kCtrlEolGroup = 1003;
    constexpr DWORD kCtrlEolCombo = 1004;

    IFileDialogCustomize *pfdc = nullptr;
    if (SUCCEEDED(pfd->QueryInterface(IID_PPV_ARGS(&pfdc))) && pfdc) {
        if (SUCCEEDED(pfdc->StartVisualGroup(kCtrlEncGroup, L"Encoding:"))) {
            if (SUCCEEDED(pfdc->AddComboBox(kCtrlEncCombo))) {
                DWORD initEncId = 1;
                for (const auto &e : encTable) {
                    pfdc->AddControlItem(kCtrlEncCombo, e.itemId, e.label);
                    if (e.encoding == ioEncoding && e.withBOM == ioWithBOM)
                        initEncId = e.itemId;
                }
                pfdc->SetSelectedControlItem(kCtrlEncCombo, initEncId);
            }
            pfdc->EndVisualGroup();
        }
        if (SUCCEEDED(pfdc->StartVisualGroup(kCtrlEolGroup, L"Line Ending:"))) {
            if (SUCCEEDED(pfdc->AddComboBox(kCtrlEolCombo))) {
                pfdc->AddControlItem(kCtrlEolCombo, 1, L"CRLF");
                pfdc->AddControlItem(kCtrlEolCombo, 2, L"LF");
                pfdc->SetSelectedControlItem(kCtrlEolCombo, ioUseCRLF ? 1 : 2);
            }
            pfdc->EndVisualGroup();
        }
    }

    QString resultPath;
    HWND hwnd = parent ? reinterpret_cast<HWND>(parent->winId()) : nullptr;
    if (SUCCEEDED(pfd->Show(hwnd))) {
        IShellItem *psi = nullptr;
        if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
            PWSTR pszPath = nullptr;
            if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                resultPath = QString::fromWCharArray(pszPath);
                CoTaskMemFree(pszPath);
            }
            psi->Release();
        }
        if (pfdc) {
            DWORD selEnc = 0;
            if (SUCCEEDED(pfdc->GetSelectedControlItem(kCtrlEncCombo, &selEnc))) {
                for (const auto &e : encTable) {
                    if (e.itemId == selEnc) {
                        ioEncoding = e.encoding;
                        ioWithBOM = e.withBOM;
                        break;
                    }
                }
            }
            DWORD selEol = 0;
            if (SUCCEEDED(pfdc->GetSelectedControlItem(kCtrlEolCombo, &selEol)))
                ioUseCRLF = (selEol == 1);
        }
    }

    if (pfdc)
        pfdc->Release();
    pfd->Release();
    return resultPath;
}
#else
QString getSaveFileNameWithMeta(
    QWidget *parent,
    const QString &title,
    const QString &initPath,
    int & /*ioEncoding*/,
    bool & /*ioWithBOM*/,
    bool & /*ioUseCRLF*/)
{
    return QFileDialog::getSaveFileName(
        parent, title, initPath,
        QObject::tr("All Files (*);;Text Files (*.txt);;Markdown Files (*.md *.markdown);;C/C++ Files (*.h *.hpp *.c *.cpp)"));
}
#endif

} // namespace

bool readTextFileWithMeta(const QString &filePath, QString &outText, int &outEncoding,
                          bool &outWithBOM, bool &outUseCRLF, QString &outError, bool *outDecodeError)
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
    connect(m_tabWidget, &QTabWidget::currentChanged, this, [this](int index) {
        if (m_actDiffMode) {
            QWidget *w = (m_tabWidget && index >= 0) ? m_tabWidget->widget(index) : nullptr;
            const QSignalBlocker sb(m_actDiffMode);
            m_actDiffMode->setChecked(w && w->property(PROP_DIFF_MODE).toBool());
        }
        updateUndoRedoEnabled();
        updateEncodingCombo();
    });
    connect(ui->action_New, &QAction::triggered, this, &MainWindow::onNewWindow);
    connect(ui->action_NewTab, &QAction::triggered, this, &MainWindow::onNewTab);
    connect(ui->action_Open, &QAction::triggered, this, &MainWindow::onOpen);
    connect(ui->action_Save, &QAction::triggered, this, &MainWindow::onSave);
    connect(ui->action_SaveAs, &QAction::triggered, this, &MainWindow::onSaveAs);
    connect(ui->action_Close, &QAction::triggered, this, &MainWindow::onClose);
    connect(ui->action_Exit, &QAction::triggered, this, &QWidget::close);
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
            if (!ui || !ui->menu_RecentFiles)
                return;
            const QPoint pos = (ui->fileToolBar->orientation() == Qt::Vertical)
                ? recentFilesBtn->mapToGlobal(QPoint(recentFilesBtn->width(), 0))
                : recentFilesBtn->mapToGlobal(QPoint(0, recentFilesBtn->height()));
            ui->menu_RecentFiles->exec(pos);
        });
        ui->fileToolBar->insertWidget(ui->action_Save, recentFilesBtn);
    }
    connect(ui->action_Undo, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = activeTextEdit())
            edit->undo();
        updateUndoRedoEnabled();
    });
    connect(ui->action_Redo, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = activeTextEdit())
            edit->redo();
        updateUndoRedoEnabled();
    });
    connect(ui->action_Cut, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = activeTextEdit())
            edit->cut();
    });
    connect(ui->action_Copy, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = activeTextEdit())
            edit->copy();
    });
    connect(ui->action_Paste, &QAction::triggered, this, [this]() {
        if (VTextEdit *edit = activeTextEdit())
            edit->paste();
    });
    if (ui->outputBar && ui->menu_View) {
        QAction *outputAct = ui->outputBar->toggleViewAction();
        outputAct->setText(tr("&OutputBar"));
        ui->menu_View->addAction(outputAct);
    }
    m_actDiffMode = ui->action_DiffMode;
    connect(m_actDiffMode, &QAction::toggled, this, &MainWindow::onToggleDiffMode);
    connect(ui->action_DiffWithFile, &QAction::triggered, this, &MainWindow::onDiffWithFile);
    m_recentDiffMenu = ui->menu_RecentDiffFiles;
    connect(m_recentDiffMenu, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_RecentDiffFiles);
    {
        auto *recentDiffBtn = new QToolButton(ui->fileToolBar);
        recentDiffBtn->setArrowType(Qt::DownArrow);
        recentDiffBtn->setAutoRaise(true);
        recentDiffBtn->setFocusPolicy(Qt::ClickFocus);
        recentDiffBtn->setToolTip(tr("Recent diff files"));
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
            if (!m_recentDiffMenu)
                return;
            const QPoint pos = (ui->fileToolBar->orientation() == Qt::Vertical)
                ? recentDiffBtn->mapToGlobal(QPoint(recentDiffBtn->width(), 0))
                : recentDiffBtn->mapToGlobal(QPoint(0, recentDiffBtn->height()));
            m_recentDiffMenu->exec(pos);
        });
        ui->fileToolBar->insertWidget(ui->action_DiffWithClipboard, recentDiffBtn);
    }
    connect(ui->action_DiffWithClipboard, &QAction::triggered, this, &MainWindow::onDiffWithClipboard);
    m_diffTimer = new QTimer(this);
    m_diffTimer->setSingleShot(true);
    m_diffTimer->setInterval(100);
    connect(m_diffTimer, &QTimer::timeout, this, [this]() {
        const QVector<QPointer<QWidget>> pending = std::move(m_pendingDiffTabs);
        m_pendingDiffTabs.clear();
        for (const QPointer<QWidget> &tab : pending) {
            if (tab)
                recomputeDiffForTab(tab.data());
        }
    });
    connect(ui->action_ViCheatSheet, &QAction::triggered, this, [this]() {
        do_output(ViEngine::cheatSheet());
    });
    connect(ui->action_AboutVivi, &QAction::triggered, this, &MainWindow::onAbout);

    setupEncodingCombo();
    applyToolbarStyle();
    if (QStyleHints *hints = QGuiApplication::styleHints()) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, &MainWindow::applyToolbarStyle);
    }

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

    auto *splitter = new QSplitter(Qt::Horizontal, m_tabWidget);
    splitter->setChildrenCollapsible(false);

    auto *edit = new VTextEdit(splitter);
    auto *miniMap = new DiffMiniMap(splitter);
    auto *diffEdit = new VTextEdit(splitter);
    miniMap->hide();
    diffEdit->hide();

    splitter->addWidget(edit);
    splitter->addWidget(miniMap);
    splitter->addWidget(diffEdit);
    splitter->setSizes({1000, 0, 0});

    auto applyFontTo = [this](VTextEdit *ed) {
        QFont f = ed->font();
        if (!m_editorFontFamily.isEmpty())
            f.setFamily(m_editorFontFamily);
        f.setPointSize(m_editorFontSize);
        ed->setEditorFont(f);
    };
    applyFontTo(edit);
    applyFontTo(diffEdit);

    auto onPendingCmd = [this](const QString &pending) {
        if (!pending.isEmpty()) {
            m_lastViPendingCmd = pending;
            statusBar()->showMessage(pending);
        } else {
            if (!m_lastViPendingCmd.isEmpty() && statusBar()->currentMessage() == m_lastViPendingCmd)
                statusBar()->clearMessage();
            m_lastViPendingCmd.clear();
        }
    };
    auto onSwitchTab = [this](int delta, int absIdx) {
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
    };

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
        onSwitchTab,
        [this, splitter](const QString &rawPath) {
            const QString trimmed = rawPath.trimmed();
            if (trimmed.isEmpty()) return;
            const QString curFp = splitter ? splitter->property(PROP_FILE_PATH).toString() : QString();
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
        onPendingCmd
    });

    diffEdit->viEngine()->setCallbacks({
        [this](const QString &msg) { statusBar()->showMessage(msg, 5000); },
        nullptr,
        [this](bool force) {
            Q_UNUSED(force);
            if (m_actDiffMode) m_actDiffMode->setChecked(false);
            else onToggleDiffMode(false);
        },
        [this]() { return m_tabWidget ? saveDiffPeer(m_tabWidget->currentIndex()) : false; },
        nullptr,
        onSwitchTab,
        nullptr,
        onPendingCmd
    });

    auto onFontZoom = [this](int delta) {
        const int newSize = qBound(3, m_editorFontSize + delta, 64);
        if (newSize != m_editorFontSize) {
            applyEditorFont(m_editorFontFamily, newSize);
            QSettings settings;
            settings.setValue(QStringLiteral("editorFontSize"), m_editorFontSize);
        }
        statusBar()->showMessage(tr("Editor Font Size: %1 pt").arg(m_editorFontSize), 5000);
    };
    edit->setFontSizeChangeCallback(onFontZoom);
    diffEdit->setFontSizeChangeCallback(onFontZoom);

    edit->setTextChangedCallback([this, splitter]() {
        updateTabTitle(splitter);
        updateUndoRedoEnabled();
        if (splitter->property(PROP_DIFF_MODE).toBool())
            scheduleDiffUpdate(splitter);
    });
    diffEdit->setTextChangedCallback([this, splitter]() {
        updateTabTitle(splitter);
        updateUndoRedoEnabled();
        if (splitter->property(PROP_DIFF_MODE).toBool())
            scheduleDiffUpdate(splitter);
    });

    edit->setApplyDiffHunkCallback([this, splitter](bool fromRight, int dispRow) {
        applyDiffHunk(splitter, fromRight, dispRow);
    });
    diffEdit->setApplyDiffHunkCallback([this, splitter](bool fromRight, int dispRow) {
        applyDiffHunk(splitter, fromRight, dispRow);
    });
    edit->setReflectDiffWordCallback([this, splitter](int srcLine, int rangeIdx, bool reverse) {
        reflectDiffWord(splitter, false, srcLine, rangeIdx, reverse);
    });
    diffEdit->setReflectDiffWordCallback([this, splitter](int srcLine, int rangeIdx, bool reverse) {
        reflectDiffWord(splitter, true, srcLine, rangeIdx, reverse);
    });
    auto getPeerWord = [](VTextEdit *peerEdit, int peerLine, int peerStart, int peerLen) -> QString {
        if (!peerEdit || !peerEdit->document() || peerLine < 0 || peerStart < 0 || peerLen <= 0)
            return QString();
        const TextDocument *doc = peerEdit->document();
        if (peerLine >= doc->lineMgr().lineCount())
            return QString();
        QString s = doc->findBlockByNumber(peerLine).text();
        if (s.endsWith(QChar('\n'))) s.chop(1);
        if (s.endsWith(QChar('\r'))) s.chop(1);
        if (peerStart + peerLen > s.size())
            return QString();
        return s.mid(peerStart, peerLen);
    };
    edit->setPeerDiffWordCallback([diffEdit, getPeerWord](int pl, int ps, int pn) {
        return getPeerWord(diffEdit, pl, ps, pn);
    });
    diffEdit->setPeerDiffWordCallback([edit, getPeerWord](int pl, int ps, int pn) {
        return getPeerWord(edit, pl, ps, pn);
    });
    edit->setLayoutChangedCallback([this, splitter]() {
        if (splitter->property(PROP_DIFF_MODE).toBool())
            scheduleDiffUpdate(splitter);
    });
    diffEdit->setLayoutChangedCallback([this, splitter]() {
        if (splitter->property(PROP_DIFF_MODE).toBool())
            scheduleDiffUpdate(splitter);
    });

    auto syncingCursor = std::make_shared<bool>(false);
    edit->setCursorChangedCallback([this, edit, diffEdit, syncingCursor]() {
        if (*syncingCursor || !edit->isDiffMode())
            return;
        *syncingCursor = true;
        syncDiffPeerCursor(edit, diffEdit);
        *syncingCursor = false;
    });
    diffEdit->setCursorChangedCallback([this, edit, diffEdit, syncingCursor]() {
        if (*syncingCursor || !diffEdit->isDiffMode())
            return;
        *syncingCursor = true;
        syncDiffPeerCursor(diffEdit, edit);
        *syncingCursor = false;
    });

    auto syncingScroll = std::make_shared<bool>(false);
    connect(edit->verticalScrollBar(), &QScrollBar::valueChanged, this, [edit, diffEdit, miniMap, syncingScroll](int val) {
        if (*syncingScroll || !edit->isDiffMode())
            return;
        *syncingScroll = true;
        if (QScrollBar *sb2 = diffEdit->verticalScrollBar())
            sb2->setValue(qBound(sb2->minimum(), val, sb2->maximum()));
        miniMap->setViewportRange(val, edit->visibleLineCount());
        *syncingScroll = false;
    });
    connect(diffEdit->verticalScrollBar(), &QScrollBar::valueChanged, this, [edit, diffEdit, miniMap, syncingScroll](int val) {
        if (*syncingScroll || !diffEdit->isDiffMode())
            return;
        *syncingScroll = true;
        if (QScrollBar *sb1 = edit->verticalScrollBar())
            sb1->setValue(qBound(sb1->minimum(), val, sb1->maximum()));
        miniMap->setViewportRange(val, edit->visibleLineCount());
        *syncingScroll = false;
    });
    miniMap->setScrollCallback([edit, diffEdit, miniMap, syncingScroll](int firstLine) {
        *syncingScroll = true;
        int clamped = firstLine;
        if (QScrollBar *sb1 = edit->verticalScrollBar()) {
            clamped = qBound(sb1->minimum(), firstLine, sb1->maximum());
            sb1->setValue(clamped);
        }
        if (QScrollBar *sb2 = diffEdit->verticalScrollBar())
            sb2->setValue(qBound(sb2->minimum(), clamped, sb2->maximum()));
        miniMap->setViewportRange(clamped, edit->visibleLineCount());
        *syncingScroll = false;
    });

    if (!filePath.isEmpty())
        splitter->setProperty(PROP_FILE_PATH, filePath);

    const QString tabTitle = title.isEmpty()
        ? QStringLiteral("Untitled-%1").arg(++m_tabNumber)
        : title;
    splitter->setProperty(PROP_BASE_TITLE, tabTitle);
    const int idx = m_tabWidget->addTab(splitter, tabTitle);
    if (!filePath.isEmpty())
        m_tabWidget->setTabToolTip(idx, filePath);
    m_tabWidget->setCurrentIndex(idx);
    return edit;
}

void MainWindow::updateTabTitle(QWidget *tab)
{
    if (!m_tabWidget || !tab)
        return;
    const int idx = m_tabWidget->indexOf(tab);
    if (idx < 0)
        return;
    const QString fp = tab->property(PROP_FILE_PATH).toString();
    QString baseTitle = !fp.isEmpty()
        ? QFileInfo(fp).fileName()
        : tab->property(PROP_BASE_TITLE).toString();
    if (baseTitle.isEmpty())
        baseTitle = QStringLiteral("Untitled");
    VTextEdit *edit = textEditAt(idx);
    const bool modified = (edit && edit->document()->isModified());
    QString display = modified ? (baseTitle + QStringLiteral(" *")) : baseTitle;
    QString tip = fp;
    if (tab->property(PROP_DIFF_MODE).toBool()) {
        QString peerLabel = tab->property(PROP_DIFF_PEER_LABEL).toString();
        if (peerLabel.isEmpty())
            peerLabel = QStringLiteral("(Empty)");
        VTextEdit *diffEdit = diffEditAt(idx);
        const bool peerMod = (diffEdit && diffEdit->document()->isModified());
        const QString peerDisplay = peerMod ? (peerLabel + QStringLiteral(" *")) : peerLabel;
        display += QStringLiteral(" \u2194 ") + peerDisplay;
        const QString peerPath = tab->property(PROP_DIFF_PEER_PATH).toString();
        if (!peerPath.isEmpty()) {
            tip = tip.isEmpty()
                ? (QStringLiteral("\u2194 ") + peerPath)
                : (tip + QStringLiteral("\n\u2194 ") + peerPath);
        }
    }
    if (m_tabWidget->tabText(idx) != display)
        m_tabWidget->setTabText(idx, display);
    if (m_tabWidget->tabToolTip(idx) != tip)
        m_tabWidget->setTabToolTip(idx, tip);
}

void MainWindow::updateUndoRedoEnabled()
{
    VTextEdit *edit = activeTextEdit();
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
    QWidget *tab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr;
    if (m_encodingCombo) {
        m_encodingCombo->setEnabled(tab != nullptr);
        if (tab) {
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
    }
    if (m_eolCombo) {
        m_eolCombo->setEnabled(tab != nullptr);
        if (tab) {
#ifdef Q_OS_WIN
            constexpr bool kDefaultUseCRLF = true;
#else
            constexpr bool kDefaultUseCRLF = false;
#endif
            const bool useCRLF = tab->property(PROP_USE_CRLF).isValid()
                ? tab->property(PROP_USE_CRLF).toBool()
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

void MainWindow::onEolChanged(int ix)
{
    if (!m_eolCombo || !m_tabWidget)
        return;
    QWidget *tab = m_tabWidget->currentWidget();
    if (!tab)
        return;
    tab->setProperty(PROP_USE_CRLF, m_eolCombo->itemData(ix).toBool());
}

void MainWindow::applyEditorFont(const QString &family, int pointSize)
{
    m_editorFontFamily = family;
    m_editorFontSize = qBound(3, pointSize, 64);
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        auto applyTo = [this](VTextEdit *ed) {
            if (!ed) return;
            QFont f = ed->font();
            if (!m_editorFontFamily.isEmpty())
                f.setFamily(m_editorFontFamily);
            f.setPointSize(m_editorFontSize);
            ed->setEditorFont(f);
        };
        applyTo(textEditAt(i));
        applyTo(diffEditAt(i));
    }
}

void MainWindow::applyToolbarStyle()
{
    const bool dark = QGuiApplication::styleHints()
        && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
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

VTextEdit *MainWindow::textEditAt(int index) const
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return nullptr;
    auto *sp = qobject_cast<QSplitter *>(m_tabWidget->widget(index));
    if (!sp || sp->count() < 1)
        return nullptr;
    return dynamic_cast<VTextEdit *>(sp->widget(0));
}

VTextEdit *MainWindow::diffEditAt(int index) const
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return nullptr;
    auto *sp = qobject_cast<QSplitter *>(m_tabWidget->widget(index));
    if (!sp || sp->count() < 3)
        return nullptr;
    return dynamic_cast<VTextEdit *>(sp->widget(2));
}

VTextEdit *MainWindow::currentTextEdit() const
{
    return m_tabWidget ? textEditAt(m_tabWidget->currentIndex()) : nullptr;
}

VTextEdit *MainWindow::currentDiffEdit() const
{
    return m_tabWidget ? diffEditAt(m_tabWidget->currentIndex()) : nullptr;
}

VTextEdit *MainWindow::activeTextEdit() const
{
    QWidget *fw = QApplication::focusWidget();
    if (VTextEdit *de = currentDiffEdit(); de && de->isVisible() && fw && (fw == de || de->isAncestorOf(fw)))
        return de;
    return currentTextEdit();
}

int MainWindow::findTabByFilePath(const QString &cleanPath) const
{
    if (!m_tabWidget || cleanPath.isEmpty())
        return -1;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (QWidget *w = m_tabWidget->widget(i)) {
            const QString fp = w->property(PROP_FILE_PATH).toString();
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
    QWidget *targetTab = nullptr;
    int targetIdx = -1;
    if (QWidget *curTab = m_tabWidget->currentWidget()) {
        if (VTextEdit *cur = currentTextEdit()) {
            const bool isUntitledEmpty = curTab->property(PROP_FILE_PATH).toString().isEmpty()
                && !curTab->property(PROP_DIFF_MODE).toBool()
                && !cur->document()->isModified()
                && cur->document()->characterCount() == 0;
            if (isUntitledEmpty) {
                targetEdit = cur;
                targetTab = curTab;
                targetIdx = m_tabWidget->currentIndex();
                m_tabWidget->setTabText(targetIdx, fileName);
                m_tabWidget->setTabToolTip(targetIdx, cleanPath);
            }
        }
    }
    if (!targetEdit) {
        targetEdit = addEditorTab(fileName, cleanPath);
        targetIdx = m_tabWidget->currentIndex();
        targetTab = m_tabWidget->currentWidget();
    }
    if (!targetEdit || !targetTab)
        return false;

    targetTab->setProperty(PROP_FILE_PATH, cleanPath);
    targetTab->setProperty(PROP_BASE_TITLE, fileName);
    targetTab->setProperty(PROP_ENCODING, encoding);
    targetTab->setProperty(PROP_WITH_BOM, withBOM);
    targetTab->setProperty(PROP_USE_CRLF, useCRLF);
    targetEdit->setPlainText(text);
    targetEdit->onSaved();
    updateTabTitle(targetTab);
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
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return false;
    QWidget *tab = m_tabWidget->widget(index);
    VTextEdit *edit = textEditAt(index);
    if (!tab || !edit)
        return false;

    int encoding = tab->property(PROP_ENCODING).isValid()
        ? tab->property(PROP_ENCODING).toInt()
        : static_cast<int>(QStringConverter::Utf8);
    bool withBOM = tab->property(PROP_WITH_BOM).isValid()
        ? tab->property(PROP_WITH_BOM).toBool()
        : false;
#ifdef Q_OS_WIN
    const bool defaultCRLF = true;
#else
    const bool defaultCRLF = false;
#endif
    bool useCRLF = tab->property(PROP_USE_CRLF).isValid()
        ? tab->property(PROP_USE_CRLF).toBool()
        : defaultCRLF;

    const QString oldPath = tab->property(PROP_FILE_PATH).toString();
    QString filePath = explicitPath.isEmpty()
        ? oldPath
        : explicitPath;
    const bool isNewPath = !explicitPath.isEmpty() || filePath.isEmpty();
    if (filePath.isEmpty()) {
        const QString dir = m_lastDir.isEmpty() ? QDir::currentPath() : m_lastDir;
        filePath = getSaveFileNameWithMeta(this, tr("Save File"), dir, encoding, withBOM, useCRLF);
        if (filePath.isEmpty())
            return false;
    }
    filePath = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());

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
    tab->setProperty(PROP_FILE_PATH, filePath);
    tab->setProperty(PROP_BASE_TITLE, QFileInfo(filePath).fileName());
    tab->setProperty(PROP_ENCODING, encoding);
    tab->setProperty(PROP_WITH_BOM, withBOM);
    tab->setProperty(PROP_USE_CRLF, useCRLF);
    edit->onSaved();
    m_tabWidget->setTabToolTip(index, filePath);
    updateTabTitle(tab);
    updateEncodingCombo();
    if (isNewPath)
        addToRecentFiles(filePath);
    statusBar()->showMessage(tr("Saved: %1").arg(filePath), 3000);
    return true;
}

bool MainWindow::saveDiffPeer(int index, const QString &explicitPath)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return false;
    QWidget *tab = m_tabWidget->widget(index);
    VTextEdit *diffEdit = diffEditAt(index);
    if (!tab || !diffEdit)
        return false;

    int encoding = tab->property(PROP_DIFF_PEER_ENCODING).isValid()
        ? tab->property(PROP_DIFF_PEER_ENCODING).toInt()
        : static_cast<int>(QStringConverter::Utf8);
    bool withBOM = tab->property(PROP_DIFF_PEER_WITH_BOM).isValid()
        ? tab->property(PROP_DIFF_PEER_WITH_BOM).toBool()
        : false;
#ifdef Q_OS_WIN
    const bool defaultCRLF = true;
#else
    const bool defaultCRLF = false;
#endif
    bool useCRLF = tab->property(PROP_DIFF_PEER_USE_CRLF).isValid()
        ? tab->property(PROP_DIFF_PEER_USE_CRLF).toBool()
        : defaultCRLF;

    QString filePath = explicitPath.isEmpty()
        ? tab->property(PROP_DIFF_PEER_PATH).toString()
        : explicitPath;
    const bool isNewPath = !explicitPath.isEmpty() || filePath.isEmpty();
    if (filePath.isEmpty()) {
        const QString dir = m_lastDir.isEmpty() ? QDir::currentPath() : m_lastDir;
        filePath = getSaveFileNameWithMeta(this, tr("Save Diff Peer File"), dir, encoding, withBOM, useCRLF);
        if (filePath.isEmpty())
            return false;
    }
    filePath = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
    if (findTabByFilePath(filePath) >= 0) {
        QMessageBox::warning(this, tr("Save Error"),
            tr("Cannot overwrite a file that is currently open in a tab:\n%1").arg(filePath));
        return false;
    }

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

    if (isNewPath) {
        const QFileInfo fi(filePath);
        tab->setProperty(PROP_DIFF_PEER_PATH, filePath);
        tab->setProperty(PROP_DIFF_PEER_LABEL, fi.fileName());
        m_lastDir = fi.absolutePath();
    }
    tab->setProperty(PROP_DIFF_PEER_ENCODING, encoding);
    tab->setProperty(PROP_DIFF_PEER_WITH_BOM, withBOM);
    tab->setProperty(PROP_DIFF_PEER_USE_CRLF, useCRLF);
    diffEdit->onSaved();
    updateTabTitle(tab);
    statusBar()->showMessage(tr("Saved: %1").arg(filePath), 3000);
    return true;
}

bool MainWindow::maybeSaveDiffPeer(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return true;
    QWidget *tab = m_tabWidget->widget(index);
    VTextEdit *diffEdit = diffEditAt(index);
    if (!tab || !diffEdit || !tab->property(PROP_DIFF_MODE).toBool() || !diffEdit->document()->isModified())
        return true;
    m_tabWidget->setCurrentIndex(index);
    QString peerName = tab->property(PROP_DIFF_PEER_LABEL).toString();
    if (peerName.isEmpty())
        peerName = tr("Diff Peer");
    const auto ret = QMessageBox::warning(
        this,
        tr("Unsaved Changes"),
        tr("'%1' (diff peer) has unsaved changes.\nDo you want to save your changes?").arg(peerName),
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
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return true;
    QWidget *tab = m_tabWidget->widget(index);
    VTextEdit *edit = textEditAt(index);
    if (edit && edit->document()->isModified()) {
        m_tabWidget->setCurrentIndex(index);
        const QString fp = tab ? tab->property(PROP_FILE_PATH).toString() : QString();
        const QString name = !fp.isEmpty() ? QFileInfo(fp).fileName() : (tab ? tab->property(PROP_BASE_TITLE).toString() : QString());
        const auto ret = QMessageBox::warning(
            this,
            tr("Unsaved Changes"),
            tr("'%1' has unsaved changes.\nDo you want to save your changes?").arg(name),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (ret == QMessageBox::Save) {
            if (!saveTab(index))
                return false;
        } else if (ret == QMessageBox::Cancel) {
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
    m_pendingDiffTabs.removeIf([w](const QPointer<QWidget> &p) { return !p || p == w; });
    if (m_diffTimer && m_diffTimer->isActive() && m_pendingDiffTabs.isEmpty())
        m_diffTimer->stop();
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
    if (!m_tabWidget || m_tabWidget->currentIndex() < 0)
        return;
    const int index = m_tabWidget->currentIndex();
    VTextEdit *de = currentDiffEdit();
    if (de && de->isVisible() && activeTextEdit() == de)
        saveDiffPeer(index);
    else
        saveTab(index);
}

void MainWindow::onSaveAs()
{
    if (!m_tabWidget || m_tabWidget->currentIndex() < 0)
        return;
    const int index = m_tabWidget->currentIndex();
    QWidget *tab = m_tabWidget->widget(index);
    if (!tab)
        return;
    VTextEdit *de = currentDiffEdit();
    const bool isDiffPeer = (de && de->isVisible() && activeTextEdit() == de);
    QString initPath = isDiffPeer
        ? tab->property(PROP_DIFF_PEER_PATH).toString()
        : tab->property(PROP_FILE_PATH).toString();
    if (initPath.isEmpty())
        initPath = m_lastDir.isEmpty() ? QDir::currentPath() : m_lastDir;

    const char *encProp = isDiffPeer ? PROP_DIFF_PEER_ENCODING : PROP_ENCODING;
    const char *bomProp = isDiffPeer ? PROP_DIFF_PEER_WITH_BOM : PROP_WITH_BOM;
    const char *eolProp = isDiffPeer ? PROP_DIFF_PEER_USE_CRLF : PROP_USE_CRLF;
    int encoding = tab->property(encProp).isValid()
        ? tab->property(encProp).toInt()
        : static_cast<int>(QStringConverter::Utf8);
    bool withBOM = tab->property(bomProp).isValid()
        ? tab->property(bomProp).toBool()
        : false;
#ifdef Q_OS_WIN
    const bool defaultCRLF = true;
#else
    const bool defaultCRLF = false;
#endif
    bool useCRLF = tab->property(eolProp).isValid()
        ? tab->property(eolProp).toBool()
        : defaultCRLF;

    const QString filePath = getSaveFileNameWithMeta(
        this,
        isDiffPeer ? tr("Save Diff Peer File As") : tr("Save As"),
        initPath,
        encoding,
        withBOM,
        useCRLF);
    if (filePath.isEmpty())
        return;
    tab->setProperty(encProp, encoding);
    tab->setProperty(bomProp, withBOM);
    tab->setProperty(eolProp, useCRLF);
    if (isDiffPeer)
        saveDiffPeer(index, filePath);
    else
        saveTab(index, filePath);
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

void MainWindow::onAbout()
{
    QMessageBox::about(
        this,
        QStringLiteral("About ViVi"),
        QStringLiteral("<p><big><b>ViVi</b></big> ") + QStringLiteral(VER_STR) + QStringLiteral("</p>"
            "<p>The efficient visual editor"
            "<br>Copyright (C) 2027 by N.Tsuda"
            "<br>Powered by C++ and <a href=\"https://www.qt.io/\">Qt ")
            + QString::fromLatin1(qVersion()) + QStringLiteral("</a></p>"));
}
