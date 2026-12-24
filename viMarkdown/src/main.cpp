#include "MainWindow.h"
#include "MathRenderer.h"
#include <QtWidgets/QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTimer>
#include <QTranslator>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("VisualSoftLab");
    QCoreApplication::setApplicationName("viMarkdown");

    //	旧アプリ名 ("TestBuffer") からの初回限定・非破壊設定マイグレーション
    {
        QSettings newSettings;
        if (!newSettings.value(QStringLiteral("_migratedFromTestBuffer"), false).toBool()) {
            QSettings oldSettings(QStringLiteral("VisualSoftLab"), QStringLiteral("TestBuffer"));
            const QStringList oldKeys = oldSettings.allKeys();
            for (const QString &k : oldKeys) {
                if (!newSettings.contains(k))
                    newSettings.setValue(k, oldSettings.value(k));
            }
            newSettings.setValue(QStringLiteral("_migratedFromTestBuffer"), true);
            newSettings.sync();
        }
    }

    const QString exeDir = QCoreApplication::applicationDirPath();
    QSettings settings;
    int lang = settings.value(KEY_LANGUAGE, SystemDefault).toInt();
    if (lang == SystemDefault) {
        if (QLocale::system().language() == QLocale::Japanese)
            lang = Japanese;
    }
    QTranslator qtTranslator;
    if (lang == Japanese) {
        if (qtTranslator.load(QStringLiteral("qtbase_ja"), exeDir + QStringLiteral("/translations"))
         || qtTranslator.load(QStringLiteral("qtbase_ja"), QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
            app.installTranslator(&qtTranslator);
        }
    }
    QTranslator translator;
    if (lang == Japanese && translator.load(QStringLiteral(":/MainWindow/viMarkdown_ja.qm"))) {
        app.installTranslator(&translator);
    }

    QString scriptPath;
    QString outLogPath;
    bool isAutoTrigger = false;
    bool useAuto = false;
    QStringList initialFiles;
    bool afterDoubleDash = false;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString &a = args[i];
        if (!afterDoubleDash) {
            if (a == QStringLiteral("--")) {
                afterDoubleDash = true;
                continue;
            }
            if (a == QStringLiteral("--run-script") && i + 1 < args.size()) {
                scriptPath = args[++i];
                continue;
            }
            if (a == QStringLiteral("--out") && i + 1 < args.size()) {
                outLogPath = args[++i];
                continue;
            }
            if (a == QStringLiteral("--auto")) {
                useAuto = true;
                continue;
            }
            if (a.startsWith(QChar('-')))
                continue;
        }
        if (!a.isEmpty()) {
            const QFileInfo fi(a);
            if (!fi.isDir())
                initialFiles.append(QDir::cleanPath(fi.absoluteFilePath()));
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

    for (const QString &fp : initialFiles)
        window.openFile(fp);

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
    const int ret = app.exec();
    MathRenderer::release();
    return ret;
}
