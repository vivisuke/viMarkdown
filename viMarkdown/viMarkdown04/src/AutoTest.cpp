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

void MainWindow::onBenchmarkPushBack(int sections)
{
    TextEdit *edit = currentTextEdit();
    if (!edit) {
        onNewTab();
        edit = currentTextEdit();
        if (!edit) return;
    }

    //	1セクション = 見出し1行 + 本文24行 = 25行（4セクション=100行, 40セクション=1000行）
    const int kSections = qMax(1, sections);
    constexpr int kBodyLinesPerSection = 24;
    const QString bodyLine = QStringLiteral("body text ").repeated(10) + QChar('\n');
    QStringList lines;
    lines.reserve(kSections * (1 + kBodyLinesPerSection));
    qsizetype totalChars = 0;
    for (int s = 1; s <= kSections; ++s) {
        const QString heading = QStringLiteral("## heading %1\n").arg(s);
        lines.append(heading);
        totalChars += heading.size();
        for (int b = 0; b < kBodyLinesPerSection; ++b) {
            lines.append(bodyLine);
            totalChars += bodyLine.size();
        }
    }

    const bool wasVi = edit->viEngine()->isEnabled();
    if (wasVi)
        edit->setViEnabled(false);

    const int totalLines = static_cast<int>(lines.size());
    do_output(QStringLiteral("\n[Benchmark] push_back %1 lines: inserting %1 lines (%2 chars) 1 line at a time...\n")
                  .arg(totalLines).arg(totalChars));

    MarkdownPreview *preview = currentPreviewEdit();
    if (preview)
        preview->resetConvertStats();

    QElapsedTimer timer;
    timer.start();
    for (const QString &line : lines) {
        TextCursor cur = edit->textCursor();
        cur.setPosition(edit->document()->characterCount());
        cur.insertText(line);
        edit->setTextCursor(cur);
        edit->notifyTextChanged();
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalLines > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalLines) : 0.0;
    do_output(QStringLiteral("[Benchmark] push_back %2 lines done: %1 ms (%2 lines, %3 chars, %4 ms/line)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
    if (preview) {
        do_output(QStringLiteral("[Benchmark] Preview convert: full=%1, diff=%2 (1-line=%3, split=%4, merge=%5)\n")
                      .arg(preview->fullConvertCount())
                      .arg(preview->diffUpdateCount())
                      .arg(preview->diffLineCount())
                      .arg(preview->diffSplitCount())
                      .arg(preview->diffMergeCount()));
    }
}

void MainWindow::onBenchmarkPushFront(int sections)
{
    TextEdit *edit = currentTextEdit();
    if (!edit) {
        onNewTab();
        edit = currentTextEdit();
        if (!edit) return;
    }

    //	1セクション = 見出し1行 + 本文24行 = 25行（4セクション=100行, 40セクション=1000行）
    const int kSections = qMax(1, sections);
    constexpr int kBodyLinesPerSection = 24;
    const QString bodyLine = QStringLiteral("body text ").repeated(10) + QChar('\n');
    QStringList lines;
    lines.reserve(kSections * (1 + kBodyLinesPerSection));
    qsizetype totalChars = 0;
    for (int s = 1; s <= kSections; ++s) {
        const QString heading = QStringLiteral("## heading %1\n").arg(s);
        lines.append(heading);
        totalChars += heading.size();
        for (int b = 0; b < kBodyLinesPerSection; ++b) {
            lines.append(bodyLine);
            totalChars += bodyLine.size();
        }
    }

    const bool wasVi = edit->viEngine()->isEnabled();
    if (wasVi)
        edit->setViEnabled(false);

    const int totalLines = static_cast<int>(lines.size());
    do_output(QStringLiteral("\n[Benchmark] push_front %1 lines: inserting %1 lines (%2 chars) 1 line at a time at pos 0...\n")
                  .arg(totalLines).arg(totalChars));

    MarkdownPreview *preview = currentPreviewEdit();
    if (preview)
        preview->resetConvertStats();

    QElapsedTimer timer;
    timer.start();
    for (qsizetype i = lines.size() - 1; i >= 0; --i) {
        TextCursor cur = edit->textCursor();
        cur.setPosition(0);
        cur.insertText(lines[i]);
        edit->setTextCursor(cur);
        edit->notifyTextChanged();
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalLines > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalLines) : 0.0;
    do_output(QStringLiteral("[Benchmark] push_front %2 lines done: %1 ms (%2 lines, %3 chars, %4 ms/line)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
    if (preview) {
        do_output(QStringLiteral("[Benchmark] Preview convert: full=%1, diff=%2 (1-line=%3, split=%4, merge=%5)\n")
                      .arg(preview->fullConvertCount())
                      .arg(preview->diffUpdateCount())
                      .arg(preview->diffLineCount())
                      .arg(preview->diffSplitCount())
                      .arg(preview->diffMergeCount()));
    }
}

void MainWindow::onBenchmarkPasteBreakdown(int sections)
{
    TextEdit *edit = currentTextEdit();
    if (!edit) {
        onNewTab();
        edit = currentTextEdit();
        if (!edit) return;
    }
    QWidget *tab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr;
    MarkdownPreview *preview = currentPreviewEdit();

    const int kSections = qMax(1, sections);
    constexpr int kBodyLinesPerSection = 24;
    const QString bodyLine = QStringLiteral("body text ").repeated(10) + QChar('\n');
    const int totalLines = kSections * (1 + kBodyLinesPerSection);
    QString payload;
    payload.reserve(kSections * (20 + kBodyLinesPerSection * bodyLine.size()));
    for (int s = 1; s <= kSections; ++s) {
        payload += QStringLiteral("## heading %1\n").arg(s);
        for (int b = 0; b < kBodyLinesPerSection; ++b)
            payload += bodyLine;
    }

    do_output(QStringLiteral("\n[Benchmark] paste %1 lines (%2 chars) breakdown...\n")
                  .arg(totalLines).arg(payload.size()));
    if (preview)
        preview->resetConvertStats();

    auto toMs = [](qint64 ns) -> double { return static_cast<double>(ns) / 1000000.0; };

    QElapsedTimer totalTimer;
    QElapsedTimer stepTimer;
    totalTimer.start();

    // 1. TextDocument + LineMgr + ViewLineMgr への一括挿入
    stepTimer.start();
    TextCursor cur = edit->textCursor();
    cur.setPosition(edit->document()->characterCount());
    cur.insertText(payload);
    const double tDocInsert = toMs(stepTimer.nsecsElapsed());

    // 2. Editor カーソル・スクロールバー・再描画要求
    stepTimer.start();
    edit->setTextCursor(cur);
    edit->refreshAfterFold();
    const double tEditorRefresh = toMs(stepTimer.nsecsElapsed());

    // 3. MarkdownPreview::updateMarkdown (setMarkdown)
    bool headingsChanged = true;
    double tPreviewUpdate = 0.0;
    double tPreviewCursor = 0.0;
    if (preview && edit->markdownHighlight() && !edit->isDiffMode()) {
        const int curLine = edit->document()->lineMgr().lineAtPos(cur.position());
        stepTimer.start();
        preview->updateMarkdown(edit->document(), curLine, &headingsChanged);
        tPreviewUpdate = toMs(stepTimer.nsecsElapsed());

        // 4. Preview カーソル同期
        stepTimer.start();
        preview->setCursorFromSrcPos(static_cast<int>(cur.position()), -1);
        tPreviewCursor = toMs(stepTimer.nsecsElapsed());
    }

    // 5. OutlineBar 更新
    stepTimer.start();
    if (tab && headingsChanged)
        updateOutlineForTab(tab);
    updateUndoRedoEnabled();
    if (tab)
        updateTabTitle(tab);
    const double tOutline = toMs(stepTimer.nsecsElapsed());

    // 6. Qt イベント処理（遅延レイアウト・初回ペイント）
    stepTimer.start();
    QApplication::processEvents();
    const double tProcessEvents = toMs(stepTimer.nsecsElapsed());

    const double tTotal = toMs(totalTimer.nsecsElapsed());

    do_output(QStringLiteral("  1. Document insert (gap_buffer/LineMgr/ViewLineMgr): %1 ms\n").arg(tDocInsert, 8, 'f', 2));
    do_output(QStringLiteral("  2. Editor refresh (scrollbars/update):               %1 ms\n").arg(tEditorRefresh, 8, 'f', 2));
    do_output(QStringLiteral("  3. Preview updateMarkdown (setMarkdown):             %1 ms\n").arg(tPreviewUpdate, 8, 'f', 2));
    do_output(QStringLiteral("  4. Preview setCursorFromSrcPos:                      %1 ms\n").arg(tPreviewCursor, 8, 'f', 2));
    do_output(QStringLiteral("  5. OutlineBar / UI update:                           %1 ms\n").arg(tOutline, 8, 'f', 2));
    do_output(QStringLiteral("  6. Qt processEvents (layout/paint):                  %1 ms\n").arg(tProcessEvents, 8, 'f', 2));
    do_output(QStringLiteral("  ------------------------------------------------------------\n"));
    do_output(QStringLiteral("  Total:                                               %1 ms\n").arg(tTotal, 8, 'f', 2));
    if (preview) {
        do_output(QStringLiteral("[Benchmark] Preview convert: full=%1, diff=%2 (1-line=%3, split=%4, merge=%5)\n")
                      .arg(preview->fullConvertCount())
                      .arg(preview->diffUpdateCount())
                      .arg(preview->diffLineCount())
                      .arg(preview->diffSplitCount())
                      .arg(preview->diffMergeCount()));
    }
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
