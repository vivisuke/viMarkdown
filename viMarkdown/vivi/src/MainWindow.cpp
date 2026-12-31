#include "MainWindow.h"
#include "TextEdit.h"
#include "ver.h"

#include <QStatusBar>
#include <QTabWidget>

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

    if (TextEdit *edit = addEditorTab())
        edit->setFocus();
}

MainWindow::~MainWindow()
{
    delete ui;
}

TextEdit *MainWindow::addEditorTab(const QString &title)
{
    if (!m_tabWidget)
        return nullptr;

    auto *edit = new TextEdit(m_tabWidget);
    edit->setMarkdownHighlight(false);
    edit->setViEnabled(true);
    edit->viEngine()->setCallbacks({
        [this](const QString &msg) { statusBar()->showMessage(msg, 5000); },
        nullptr,
        nullptr,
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
        nullptr,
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

    const QString tabTitle = title.isEmpty()
        ? QStringLiteral("Untitled-%1").arg(++m_tabNumber)
        : title;
    const int idx = m_tabWidget->addTab(edit, tabTitle);
    m_tabWidget->setCurrentIndex(idx);
    return edit;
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
