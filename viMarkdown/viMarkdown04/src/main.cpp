#include "MainWindow.h"
#include <QtWidgets/QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("VisualSoftLab");
    QCoreApplication::setApplicationName("TestBuffer");

    QString scriptPath;
    QString outLogPath;
    bool isAutoTrigger = false;
    bool useAuto = false;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == QStringLiteral("--run-script") && i + 1 < args.size()) {
            scriptPath = args[++i];
        } else if (args[i] == QStringLiteral("--out") && i + 1 < args.size()) {
            outLogPath = args[++i];
        } else if (args[i] == QStringLiteral("--auto")) {
            useAuto = true;
        }
    }
    if (scriptPath.isEmpty() && useAuto) {
        const QStringList candidates = {
            QDir::cleanPath(QCoreApplication::applicationDirPath() + QStringLiteral("/auto_test.txt")),
            QDir::cleanPath(QCoreApplication::applicationDirPath() + QStringLiteral("/../../viMarkdown04/auto_test.txt")),
        };
        for (const QString &cand : candidates) {
            if (QFileInfo::exists(cand)) {
                scriptPath = cand;
                outLogPath = QDir::cleanPath(QFileInfo(cand).absolutePath() + QStringLiteral("/auto_test.out.txt"));
                isAutoTrigger = true;
                break;
            }
        }
    }

    MainWindow window;
    if (!scriptPath.isEmpty())
        window.setAutomationMode(true);
    window.show();

    if (!scriptPath.isEmpty()) {
        QTimer::singleShot(100, &window, [&window, &app, scriptPath, outLogPath, isAutoTrigger]() {
            const bool ok = window.runAutomationScript(scriptPath, outLogPath);
            if (isAutoTrigger)
                QFile::remove(scriptPath);
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (auto *mw = qobject_cast<MainWindow *>(w))
                    mw->setAutomationMode(true);
            }
            app.exit(ok ? 0 : 1);
        });
    }
    return app.exec();
}
