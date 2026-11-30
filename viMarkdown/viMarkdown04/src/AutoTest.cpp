#include "MainWindow.h"
#include "MarkdownPreview.h"
#include "TextEdit.h"
#include "GapBufferTest.h"
#include "LineMgrTest.h"
#include "ViewLineMgrTest.h"
#include "TextDocumentTest.h"
#include "ViTest.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QKeyEvent>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QStringConverter>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QTreeWidget>

void MainWindow::onBenchmarkPushBack()
{
    TextEdit *edit = currentTextEdit();
    if (!edit) {
        onNewTab();
        edit = currentTextEdit();
        if (!edit) return;
    }

    //	1セクション = 見出し1行 + 本文24行 = 25行、4セクションで合計100行
    constexpr int kSections = 4;
    constexpr int kBodyLinesPerSection = 24;
    const QString bodyLine = QStringLiteral("body text ").repeated(10) + QChar('\n');
    QString payload;
    payload.reserve(kSections * (16 + kBodyLinesPerSection * bodyLine.size()));
    for (int s = 1; s <= kSections; ++s) {
        payload += QStringLiteral("## heading %1\n").arg(s);
        for (int b = 0; b < kBodyLinesPerSection; ++b)
            payload += bodyLine;
    }

    const bool wasVi = edit->viEngine()->isEnabled();
    if (wasVi)
        edit->setViEnabled(false);

    //	文書末尾へ移動してから1文字ずつ挿入
    TextCursor cur = edit->textCursor();
    cur.setPosition(edit->document()->characterCount());
    edit->setTextCursor(cur);

    const int totalLines = kSections * (1 + kBodyLinesPerSection);
    const qsizetype totalChars = payload.size();
    do_output(QStringLiteral("\n[Benchmark] Push_back: inserting %1 lines (%2 chars) 1 char at a time...\n")
                  .arg(totalLines).arg(totalChars));

    QElapsedTimer timer;
    timer.start();
    for (qsizetype i = 0; i < totalChars; ++i) {
        const QChar ch = payload[i];
        if (ch == QChar('\n')) {
            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
            edit->replayKeyEvent(&ev);
        } else {
            QKeyEvent ev(QEvent::KeyPress, 0, Qt::NoModifier, QString(ch));
            edit->replayKeyEvent(&ev);
        }
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalChars > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalChars) : 0.0;
    do_output(QStringLiteral("[Benchmark] Push_back done: %1 ms (%2 lines, %3 chars, %4 ms/char)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
}

void MainWindow::onBenchmarkPushFront()
{
    TextEdit *edit = currentTextEdit();
    if (!edit) {
        onNewTab();
        edit = currentTextEdit();
        if (!edit) return;
    }

    //	1セクション = 見出し1行 + 本文24行 = 25行、4セクションで合計100行
    constexpr int kSections = 4;
    constexpr int kBodyLinesPerSection = 24;
    const QString bodyLine = QStringLiteral("body text ").repeated(10) + QChar('\n');
    QString payload;
    payload.reserve(kSections * (16 + kBodyLinesPerSection * bodyLine.size()));
    for (int s = 1; s <= kSections; ++s) {
        payload += QStringLiteral("## heading %1\n").arg(s);
        for (int b = 0; b < kBodyLinesPerSection; ++b)
            payload += bodyLine;
    }

    const bool wasVi = edit->viEngine()->isEnabled();
    if (wasVi)
        edit->setViEnabled(false);

    const int totalLines = kSections * (1 + kBodyLinesPerSection);
    const qsizetype totalChars = payload.size();
    do_output(QStringLiteral("\n[Benchmark] push_front: inserting %1 lines (%2 chars) 1 char at a time at pos 0...\n")
                  .arg(totalLines).arg(totalChars));

    QElapsedTimer timer;
    timer.start();
    for (qsizetype i = totalChars - 1; i >= 0; --i) {
        TextCursor cur = edit->textCursor();
        cur.setPosition(0);
        edit->setTextCursor(cur);
        const QChar ch = payload[i];
        if (ch == QChar('\n')) {
            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
            edit->replayKeyEvent(&ev);
        } else {
            QKeyEvent ev(QEvent::KeyPress, 0, Qt::NoModifier, QString(ch));
            edit->replayKeyEvent(&ev);
        }
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalChars > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalChars) : 0.0;
    do_output(QStringLiteral("[Benchmark] push_front done: %1 ms (%2 lines, %3 chars, %4 ms/char)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
}

bool MainWindow::runAutomationScript(const QString &scriptPath, const QString &outLogPath)
{
    m_automationMode = true;
    QStringList logLines;
    auto log = [&](const QString &msg) {
        logLines.append(msg);
    };
    auto flushLog = [&]() {
        const QString dstPath = outLogPath.isEmpty() ? (scriptPath + QStringLiteral(".out.txt")) : outLogPath;
        QFile outFile(dstPath);
        if (outFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            QTextStream ts(&outFile);
            ts.setEncoding(QStringConverter::Utf8);
            for (const QString &l : logLines)
                ts << l << '\n';
        }
    };
    auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(qMax(1, ms), &loop, &QEventLoop::quit);
        loop.exec();
    };
    auto resolveTargetWidget = [&](const QString &focusName) -> QWidget * {
        if (focusName == QStringLiteral("preview"))
            return currentPreviewEdit();
        if (focusName == QStringLiteral("diff"))
            return currentDiffEdit();
        return currentTextEdit();
    };

    QFile scriptFile(scriptPath);
    if (!scriptFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        log(QStringLiteral("[ERROR] Cannot open script: %1").arg(scriptPath));
        flushLog();
        return false;
    }

    QTextStream in(&scriptFile);
    in.setEncoding(QStringConverter::Utf8);
    QString currentFocus = QStringLiteral("editor");
    bool allOk = true;
    int lineNo = 0;

    log(QStringLiteral("[START] script=%1").arg(scriptPath));
    while (!in.atEnd()) {
        ++lineNo;
        const QString rawLine = in.readLine();
        const QString trimmed = rawLine.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QChar('#')))
            continue;

        const qsizetype sp = trimmed.indexOf(QChar(' '));
        const QString cmd = (sp < 0) ? trimmed : trimmed.left(sp);
        const QString arg = (sp < 0) ? QString() : trimmed.mid(sp + 1).trimmed();

        if (cmd == QStringLiteral("wait")) {
            waitMs(arg.toInt());
        } else if (cmd == QStringLiteral("resize")) {
            const QStringList wh = arg.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            if (wh.size() >= 2) {
                resize(wh[0].toInt(), wh[1].toInt());
                waitMs(50);
            }
        } else if (cmd == QStringLiteral("open")) {
            const bool ok = openFile(arg);
            log(QStringLiteral("[L%1] open %2 -> %3").arg(lineNo).arg(arg, ok ? QStringLiteral("OK") : QStringLiteral("FAIL")));
            if (!ok) allOk = false;
            waitMs(50);
        } else if (cmd == QStringLiteral("new_tab")) {
            onNewTab();
            waitMs(30);
        } else if (cmd == QStringLiteral("focus")) {
            currentFocus = arg.toLower();
            if (QWidget *w = resolveTargetWidget(currentFocus)) {
                w->setFocus();
                log(QStringLiteral("[L%1] focus %2 -> OK").arg(lineNo).arg(currentFocus));
            } else {
                log(QStringLiteral("[L%1] focus %2 -> NULL").arg(lineNo).arg(currentFocus));
                allOk = false;
            }
            waitMs(20);
        } else if (cmd == QStringLiteral("type")) {
            QWidget *target = resolveTargetWidget(currentFocus);
            if (!target) {
                log(QStringLiteral("[L%1] type -> no target").arg(lineNo));
                allOk = false;
            } else {
                target->setFocus();
                for (qsizetype i = 0; i < arg.size(); ++i) {
                    QChar ch = arg[i];
                    if (ch == QChar('\\') && i + 1 < arg.size()) {
                        const QChar nxt = arg[i + 1];
                        if (nxt == QChar('n')) {
                            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
                            QApplication::sendEvent(target, &ev);
                            ++i;
                            continue;
                        } else if (nxt == QChar('t')) {
                            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
                            QApplication::sendEvent(target, &ev);
                            ++i;
                            continue;
                        } else if (nxt == QChar('\\')) {
                            ch = QChar('\\');
                            ++i;
                        }
                    }
                    QKeyEvent ev(QEvent::KeyPress, 0, Qt::NoModifier, QString(ch));
                    QApplication::sendEvent(target, &ev);
                }
                waitMs(30);
            }
        } else if (cmd == QStringLiteral("key")) {
            QWidget *target = resolveTargetWidget(currentFocus);
            if (!target) {
                log(QStringLiteral("[L%1] key %2 -> no target").arg(lineNo).arg(arg));
                allOk = false;
            } else {
                target->setFocus();
                Qt::KeyboardModifiers mods = Qt::NoModifier;
                QString keyName = arg;
                while (true) {
                    if (keyName.startsWith(QStringLiteral("Ctrl+"), Qt::CaseInsensitive)) {
                        mods |= Qt::ControlModifier;
                        keyName = keyName.mid(5);
                    } else if (keyName.startsWith(QStringLiteral("Shift+"), Qt::CaseInsensitive)) {
                        mods |= Qt::ShiftModifier;
                        keyName = keyName.mid(6);
                    } else if (keyName.startsWith(QStringLiteral("Alt+"), Qt::CaseInsensitive)) {
                        mods |= Qt::AltModifier;
                        keyName = keyName.mid(4);
                    } else {
                        break;
                    }
                }
                int qtKey = 0;
                QString keyText;
                if (keyName.compare(QStringLiteral("Return"), Qt::CaseInsensitive) == 0
                    || keyName.compare(QStringLiteral("Enter"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Return;
                    keyText = QStringLiteral("\n");
                } else if (keyName.compare(QStringLiteral("Backspace"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Backspace;
                } else if (keyName.compare(QStringLiteral("Delete"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Delete;
                } else if (keyName.compare(QStringLiteral("Tab"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Tab;
                    keyText = QStringLiteral("\t");
                } else if (keyName.compare(QStringLiteral("Backtab"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Backtab;
                } else if (keyName.compare(QStringLiteral("Left"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Left;
                } else if (keyName.compare(QStringLiteral("Right"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Right;
                } else if (keyName.compare(QStringLiteral("Up"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Up;
                } else if (keyName.compare(QStringLiteral("Down"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Down;
                } else if (keyName.compare(QStringLiteral("Home"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Home;
                } else if (keyName.compare(QStringLiteral("End"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_End;
                } else if (keyName.compare(QStringLiteral("Escape"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Escape;
                } else if (keyName.size() == 1) {
                    const QChar c = keyName[0].toUpper();
                    qtKey = c.unicode();
                    if (mods == Qt::NoModifier)
                        keyText = keyName;
                }
                if (qtKey != 0) {
                    QKeyEvent ev(QEvent::KeyPress, qtKey, mods, keyText);
                    QApplication::sendEvent(target, &ev);
                    waitMs(30);
                } else {
                    log(QStringLiteral("[L%1] unknown key: %2").arg(lineNo).arg(arg));
                    allOk = false;
                }
            }
        } else if (cmd == QStringLiteral("action")) {
            const QString a = arg.toLower();
            TextEdit *edit = activeTextEdit();
            if (a == QStringLiteral("heading") && edit) edit->toggleHeading();
            else if (a == QStringLiteral("list") && edit) edit->toggleList();
            else if (a == QStringLiteral("seqnum") && edit) edit->toggleSeqNum();
            else if (a == QStringLiteral("checkbox") && edit) edit->toggleCheckbox();
            else if (a == QStringLiteral("indent") && edit) edit->indent();
            else if (a == QStringLiteral("unindent") && edit) edit->unindent();
            else if (a == QStringLiteral("undo")) onUndo();
            else if (a == QStringLiteral("redo")) onRedo();
            else if (a == QStringLiteral("diff_on") && m_actDiffMode) m_actDiffMode->setChecked(true);
            else if (a == QStringLiteral("diff_off") && m_actDiffMode) m_actDiffMode->setChecked(false);
            else if (a == QStringLiteral("vi_on")) ui->action_ViKeybind->setChecked(true);
            else if (a == QStringLiteral("vi_off")) ui->action_ViKeybind->setChecked(false);
            else if (a == QStringLiteral("new_window")) onNewWindow();
            else if (a == QStringLiteral("save")) onSave();
            else if (a == QStringLiteral("test_gap_buffer")) do_test_gapBuffer(this);
            else if (a == QStringLiteral("test_replace_all")) do_perf_replaceAll(this);
            else if (a == QStringLiteral("test_line_mgr")) do_test_lineMgr(this);
            else if (a == QStringLiteral("test_view_line_mgr")) do_test_viewLineMgr(this);
            else if (a == QStringLiteral("test_text_document")) do_test_textDocument(this);
            else if (a == QStringLiteral("test_vi")) do_test_vi(this);
            else {
                log(QStringLiteral("[L%1] unknown action: %2").arg(lineNo).arg(arg));
                allOk = false;
            }
            waitMs(50);
        } else if (cmd == QStringLiteral("dump_state")) {
            log(QStringLiteral("--- STATE (L%1) ---").arg(lineNo));
            log(QStringLiteral("windowTitle=%1").arg(windowTitle()));
            if (m_tabWidget) {
                log(QStringLiteral("tabCount=%1 currentIndex=%2").arg(m_tabWidget->count()).arg(m_tabWidget->currentIndex()));
                for (int i = 0; i < m_tabWidget->count(); ++i)
                    log(QStringLiteral("  tab[%1]=%2").arg(i).arg(m_tabWidget->tabText(i)));
            }
            if (TextEdit *edit = currentTextEdit()) {
                const TextCursor tc = edit->textCursor();
                const int ln = edit->document()->lineMgr().lineAtPos(tc.position());
                const int col = static_cast<int>(tc.position() - edit->document()->lineMgr().lineStartPos(ln));
                log(QStringLiteral("editor: chars=%1 lines=%2 modified=%3 cursor=(pos=%4, ln=%5, col=%6)")
                    .arg(edit->document()->characterCount())
                    .arg(edit->document()->lineMgr().lineCount())
                    .arg(edit->document()->isModified() ? 1 : 0)
                    .arg(tc.position()).arg(ln).arg(col));
            }
            if (m_outlineTree) {
                QStringList tops;
                for (int i = 0; i < m_outlineTree->topLevelItemCount(); ++i)
                    tops.append(m_outlineTree->topLevelItem(i)->text(0));
                log(QStringLiteral("outlineTops=[%1]").arg(tops.join(QStringLiteral(", "))));
            }
        } else if (cmd == QStringLiteral("dump_text")) {
            log(QStringLiteral("--- EDITOR TEXT (L%1) ---").arg(lineNo));
            if (TextEdit *edit = currentTextEdit())
                log(edit->toPlainText());
            log(QStringLiteral("--- END EDITOR TEXT ---"));
        } else if (cmd == QStringLiteral("dump_preview")) {
            log(QStringLiteral("--- PREVIEW TEXT (L%1) ---").arg(lineNo));
            if (MarkdownPreview *prv = currentPreviewEdit())
                log(prv->toPlainText());
            log(QStringLiteral("--- END PREVIEW TEXT ---"));
        } else if (cmd == QStringLiteral("dump_output")) {
            log(QStringLiteral("--- OUTPUT TEXT (L%1) ---").arg(lineNo));
            if (ui && ui->plainTextEdit)
                log(ui->plainTextEdit->toPlainText());
            log(QStringLiteral("--- END OUTPUT TEXT ---"));
        } else if (cmd == QStringLiteral("screenshot")) {
            waitMs(80);
            const QPixmap pm = grab();
            const bool saved = pm.save(arg);
            log(QStringLiteral("[L%1] screenshot %2 (%3x%4) -> %5")
                .arg(lineNo).arg(arg).arg(pm.width()).arg(pm.height())
                .arg(saved ? QStringLiteral("OK") : QStringLiteral("FAIL")));
            if (!saved) allOk = false;
        } else {
            log(QStringLiteral("[L%1] unknown command: %2").arg(lineNo).arg(cmd));
            allOk = false;
        }
    }
    log(QStringLiteral("[END] status=%1").arg(allOk ? QStringLiteral("OK") : QStringLiteral("FAIL")));
    flushLog();
    return allOk;
}
