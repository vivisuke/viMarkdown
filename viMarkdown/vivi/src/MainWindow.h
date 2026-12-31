#pragma once

#include <QtWidgets/QMainWindow>
#include <QString>
#include "ui_MainWindow.h"

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindowClass; };
QT_END_NAMESPACE

class QTabWidget;
class TextEdit;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

private:
    TextEdit *addEditorTab(const QString &title = QString());
    void onNewWindow();
    void onNewTab();
    void onTabCloseRequested(int index);

    Ui::MainWindowClass *ui;
    QTabWidget *m_tabWidget = nullptr;
    int m_tabNumber = 0;
    QString m_lastViPendingCmd;
};
