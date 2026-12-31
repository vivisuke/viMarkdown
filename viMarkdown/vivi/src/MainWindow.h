#pragma once

#include <QtWidgets/QMainWindow>
#include <QString>
#include "ui_MainWindow.h"

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindowClass; };
QT_END_NAMESPACE

class QComboBox;
class QTabWidget;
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
    VTextEdit *currentTextEdit() const;
    int findTabByFilePath(const QString &cleanPath) const;
    void updateTabTitle(VTextEdit *edit);
    void updateUndoRedoEnabled();
    void setupEncodingCombo();
    void updateEncodingCombo();
    void onEncodingChanged(int ix);
    void onEolChanged(int ix);
    void applyEditorFont(const QString &family, int pointSize);
    bool saveTab(int index, const QString &explicitPath = QString());
    bool maybeSaveTab(int index);
    void closeTabForce(int index);
    void onNewWindow();
    void onNewTab();
    void onOpen();
    void onSave();
    void onClose();
    void onTabCloseRequested(int index);
    void addToRecentFiles(const QString &fullPath);
    void onAboutToShow_RecentFiles();
    void onAbout();

    Ui::MainWindowClass *ui;
    QTabWidget *m_tabWidget = nullptr;
    QComboBox *m_encodingCombo = nullptr;
    QComboBox *m_eolCombo = nullptr;
    int m_tabNumber = 0;
    QString m_editorFontFamily;
    int m_editorFontSize = 10;
    QString m_lastDir;
    QString m_lastViPendingCmd;
};
