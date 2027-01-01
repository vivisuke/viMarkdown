#pragma once

#include <QtWidgets/QMainWindow>
#include <QPointer>
#include <QString>
#include <QVector>
#include "ui_MainWindow.h"

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindowClass; };
QT_END_NAMESPACE

class QAction;
class QComboBox;
class QMenu;
class QTabWidget;
class QTimer;
class TextEdit;
class VTextEdit;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    bool openFile(const QString &filePath);
    void do_output(const QString &txt);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    VTextEdit *addEditorTab(const QString &title = QString(), const QString &filePath = QString());
    VTextEdit *textEditAt(int index) const;
    VTextEdit *diffEditAt(int index) const;
    VTextEdit *currentTextEdit() const;
    VTextEdit *currentDiffEdit() const;
    VTextEdit *activeTextEdit() const;
    int findTabByFilePath(const QString &cleanPath) const;
    void updateTabTitle(QWidget *tab);
    void updateUndoRedoEnabled();
    void setupEncodingCombo();
    void updateEncodingCombo();
    void onEncodingChanged(int ix);
    void onEolChanged(int ix);
    void applyEditorFont(const QString &family, int pointSize);
    void applyToolbarStyle();
    bool saveTab(int index, const QString &explicitPath = QString());
    bool saveDiffPeer(int index, const QString &explicitPath = QString());
    bool maybeSaveDiffPeer(int index);
    bool maybeSaveTab(int index);
    void closeTabForce(int index);
    void onToggleDiffMode(bool checked);
    void onDiffWithFile();
    bool diffWithFilePath(const QString &filePath);
    void onDiffWithClipboard();
    void addToRecentDiffFiles(const QString &fullPath);
    void onAboutToShow_RecentDiffFiles();
    void scheduleDiffUpdate(QWidget *tab);
    void recomputeDiffForTab(QWidget *tab);
    void applyDiffHunk(QWidget *tab, bool fromRight, int dispRow);
    void reflectDiffWord(QWidget *tab, bool fromRight, int srcLine, int rangeIdx, bool reverse = false);
    void syncDiffPeerCursor(TextEdit *srcEdit, TextEdit *dstEdit);
    void onNewWindow();
    void onNewTab();
    void onOpen();
    void onSave();
    void onSaveAs();
    void onClose();
    void onTabCloseRequested(int index);
    void addToRecentFiles(const QString &fullPath);
    void onAboutToShow_RecentFiles();
    void onAbout();

    Ui::MainWindowClass *ui;
    QTabWidget *m_tabWidget = nullptr;
    QComboBox *m_encodingCombo = nullptr;
    QComboBox *m_eolCombo = nullptr;
    QAction *m_actDiffMode = nullptr;
    QMenu *m_recentDiffMenu = nullptr;
    QTimer *m_diffTimer = nullptr;
    QVector<QPointer<QWidget>> m_pendingDiffTabs;
    int m_tabNumber = 0;
    QString m_editorFontFamily;
    int m_editorFontSize = 10;
    QString m_lastDir;
    QString m_lastViPendingCmd;
};
