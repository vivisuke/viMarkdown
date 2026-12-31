#include "MainWindow.h"
#include "TextEdit.h"
#include "ver.h"

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
#include <QStringConverter>
#include <QStringDecoder>
#include <QTabWidget>
#include <optional>
#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {
constexpr const char *PROP_FILE_PATH = "filePath";
constexpr const char *PROP_ENCODING = "encoding";
constexpr const char *PROP_WITH_BOM = "withBOM";
constexpr const char *PROP_USE_CRLF = "useCRLF";
constexpr int kEncodingEucJp = 10001;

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

    outUseCRLF = outText.contains(QStringLiteral("\r\n"));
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

    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setTabsClosable(true);
    m_tabWidget->setMovable(true);
    m_tabWidget->setDocumentMode(true);
    setCentralWidget(m_tabWidget);

    connect(m_tabWidget, &QTabWidget::tabCloseRequested, this, &MainWindow::onTabCloseRequested);
    connect(ui->action_New, &QAction::triggered, this, &MainWindow::onNewWindow);
    connect(ui->action_NewTab, &QAction::triggered, this, &MainWindow::onNewTab);
    connect(ui->action_Open, &QAction::triggered, this, &MainWindow::onOpen);
    connect(ui->action_Close, &QAction::triggered, this, &MainWindow::onClose);
    connect(ui->action_Exit, &QAction::triggered, this, &QWidget::close);

    if (TextEdit *edit = addEditorTab())
        edit->setFocus();
}

MainWindow::~MainWindow()
{
    delete ui;
}

TextEdit *MainWindow::addEditorTab(const QString &title, const QString &filePath)
{
    if (!m_tabWidget)
        return nullptr;

    auto *edit = new TextEdit(m_tabWidget);
    edit->setPlaceholderText(QString());
    edit->setMarkdownHighlight(false);
    edit->setViEnabled(true);
    edit->viEngine()->setCallbacks({
        [this](const QString &msg) { statusBar()->showMessage(msg, 5000); },
        nullptr,
        [this](bool) { onClose(); },
        nullptr,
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

    if (!filePath.isEmpty())
        edit->setProperty(PROP_FILE_PATH, filePath);

    const QString tabTitle = title.isEmpty()
        ? QStringLiteral("Untitled-%1").arg(++m_tabNumber)
        : title;
    const int idx = m_tabWidget->addTab(edit, tabTitle);
    if (!filePath.isEmpty())
        m_tabWidget->setTabToolTip(idx, filePath);
    m_tabWidget->setCurrentIndex(idx);
    return edit;
}

TextEdit *MainWindow::textEditAt(int index) const
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return nullptr;
    return dynamic_cast<TextEdit *>(m_tabWidget->widget(index));
}

TextEdit *MainWindow::currentTextEdit() const
{
    return m_tabWidget ? textEditAt(m_tabWidget->currentIndex()) : nullptr;
}

int MainWindow::findTabByFilePath(const QString &cleanPath) const
{
    if (!m_tabWidget || cleanPath.isEmpty())
        return -1;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (TextEdit *ed = textEditAt(i)) {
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
        if (TextEdit *ed = textEditAt(existing))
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

    TextEdit *targetEdit = nullptr;
    int targetIdx = -1;
    if (TextEdit *cur = currentTextEdit()) {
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
    targetEdit->setProperty(PROP_ENCODING, encoding);
    targetEdit->setProperty(PROP_WITH_BOM, withBOM);
    targetEdit->setProperty(PROP_USE_CRLF, useCRLF);
    targetEdit->setPlainText(text);
    targetEdit->onSaved();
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
    if (TextEdit *edit = addEditorTab())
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

void MainWindow::onClose()
{
    if (m_tabWidget && m_tabWidget->currentIndex() >= 0)
        onTabCloseRequested(m_tabWidget->currentIndex());
}

void MainWindow::onTabCloseRequested(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return;
    QWidget *w = m_tabWidget->widget(index);
    m_tabWidget->removeTab(index);
    delete w;
    if (m_tabWidget->count() == 0) {
        if (TextEdit *edit = addEditorTab())
            edit->setFocus();
    }
}
