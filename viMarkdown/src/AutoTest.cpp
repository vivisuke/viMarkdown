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
#include <QSplitter>
#include <QStatusBar>
#include <QStringConverter>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QTreeWidget>
#include <algorithm>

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

    QElapsedTimer timer;
    timer.start();
    for (const QString &line : lines) {
        const int pos = static_cast<int>(edit->document()->characterCount());
        edit->applyRawEdit(pos, pos, line);
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalLines > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalLines) : 0.0;
    do_output(QStringLiteral("[Benchmark] push_back %2 lines done: %1 ms (%2 lines, %3 chars, %4 ms/line)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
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

    QElapsedTimer timer;
    timer.start();
    for (qsizetype i = lines.size() - 1; i >= 0; --i) {
        edit->applyRawEdit(0, 0, lines[i]);
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalLines > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalLines) : 0.0;
    do_output(QStringLiteral("[Benchmark] push_front %2 lines done: %1 ms (%2 lines, %3 chars, %4 ms/line)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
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
    MarkdownPreview *preview = currentRichPreview();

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

    auto toMs = [](qint64 ns) -> double { return static_cast<double>(ns) / 1000000.0; };

    QElapsedTimer totalTimer;
    QElapsedTimer stepTimer;
    totalTimer.start();

    // 1. TextDocument + LineMgr + ViewLineMgr への一括挿入
    stepTimer.start();
    TextCursor cur = edit->textCursor();
    const int startPos = static_cast<int>(edit->document()->characterCount());
    const int startLine = edit->document()->lineMgr().lineAtPos(startPos);
    cur.setPosition(startPos);
    cur.insertText(payload);
    const double tDocInsert = toMs(stepTimer.nsecsElapsed());

    // 2. Editor カーソル・スクロールバー・再描画要求
    stepTimer.start();
    edit->setTextCursor(cur);
    edit->refreshAfterFold();
    const double tEditorRefresh = toMs(stepTimer.nsecsElapsed());

    // 3. MarkdownPreview::updateMarkdown (Fast Path D)
    bool headingsChanged = true;
    double tPreviewUpdate = 0.0;
    double tPreviewCursor = 0.0;
    if (preview && edit->markdownHighlight() && !edit->isDiffMode()) {
        stepTimer.start();
        preview->updateMarkdown(edit->document(), startLine, &headingsChanged);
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
}

bool MainWindow::runAutomationScript(const QString &scriptPath, const QString &outLogPath)
{
    const bool prevAutomationMode = m_automationMode;
    m_automationMode = true;
    QPointer<MainWindow> selfGuard(this);
    struct AutomationModeReset {
        QPointer<MainWindow> win;
        bool prev = false;
        ~AutomationModeReset() {
            if (win)
                win->m_automationMode = prev;
        }
    } automationReset{ selfGuard, prevAutomationMode };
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
            return currentRichPreview();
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
        if (!selfGuard)
            return false;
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
                    QString seq(ch);
                    if (ch.isHighSurrogate() && i + 1 < arg.size() && arg[i + 1].isLowSurrogate())
                        seq.append(arg[++i]);
                    const int k = (seq.size() == 1 && ch.unicode() < 0x80) ? ch.toUpper().unicode() : 0;
                    QKeyEvent ev(QEvent::KeyPress, k, Qt::NoModifier, seq);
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
                } else if (keyName.compare(QStringLiteral("PageUp"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_PageUp;
                } else if (keyName.compare(QStringLiteral("PageDown"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_PageDown;
                } else if ((keyName.startsWith(QChar('F')) || keyName.startsWith(QChar('f'))) && keyName.size() >= 2 && keyName.size() <= 3) {
                    bool okF = false;
                    const int fn = keyName.mid(1).toInt(&okF);
                    if (okF && fn >= 1 && fn <= 12)
                        qtKey = Qt::Key_F1 + (fn - 1);
                } else if (keyName.size() == 1) {
                    const QChar c = keyName[0].toUpper();
                    qtKey = c.unicode();
                    if (mods == Qt::NoModifier)
                        keyText = keyName;
                    else if (mods == Qt::ShiftModifier)
                        keyText = keyName.toUpper();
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
            if (MarkdownPreview *prv = currentRichPreview()) {
                QString out;
                const auto &blks = prv->blocks();
                for (size_t bi = 0; bi < blks.size(); ++bi) {
                    if (bi > 0)
                        out.append(QChar('\n'));
                    out.append(blks[bi].displayText);
                }
                log(out);
            }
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

//----------------------------------------------------------------------
//	Diff 自動テスト（v0.3 AutoTest.cpp のランナー・テストケースを v0.4 へ移植）
//----------------------------------------------------------------------
namespace {
QStringList g_diffTestCase[] = {
    {"Basic diff test",
        "=aaa\n",
        "=aaa\n",
    },
    {"Delete left/right with modify",
        "=aaa\n"
        "!《bbb》\n"
        "=ccc\n"
        "+ddd\n",
        "=aaa\n"
        "!《xxx》\n"
        "=ccc\n"
        "-\n",
        "d4",
        "=aaa\n"
        "!《bbb》\n"
        "=ccc\n",
        "=aaa\n"
        "!《xxx》\n"
        "=ccc\n",
        "Rd2",
        "=aaa\n"
        "+bbb\n"
        "=ccc\n",
        "=aaa\n"
        "-\n"
        "=ccc\n",
    },
    {"Char delete and undo redo",
        "=aaa\n"
        "=bbb\n",
        "=aaa\n"
        "=bbb\n",
        "@1:2x",
        "!《aa》\n"
        "=bbb\n",
        "!《aaa》\n"
        "=bbb\n",
        "u",
        "=aaa\n"
        "=bbb\n",
        "=aaa\n"
        "=bbb\n",
        "U",
        "!《aa》\n"
        "=bbb\n",
        "!《aaa》\n"
        "=bbb\n",
        "R@2:1x",
        "!《aa》\n"
        "!《bbb》\n",
        "!《aaa》\n"
        "!《bb》\n",
    },
    {"Insert word on left",
        "=aaa bbb\n",
        "=aaa bbb\n",
        "L@1:5iXXX \x1b",
        "!aaa 《XXX 》bbb\n",
        "!aaa 《》bbb\n",
    },
    {"Insert word on right",
        "=aaa bbb\n",
        "=aaa bbb\n",
        "R@1:5iXXX \x1b",
        "!aaa 《》bbb\n",
        "!aaa 《XXX 》bbb\n",
    },
    {"Join lines",
        "!《aaa》\n"
        "=bbb\n",
        "!《aaabbb》\n"
        "=bbb\n",
        "J1",
        "!《aaa 》bbb\n"
        "-\n",
        "!《aaabbb》\n"
        "!bbb\n",
        "RJ1",
        "!《aaa》 bbb\n",
        "!《aaabbb》 bbb\n",
    },
    {"Unequal modify lines",
        "!《aaa》\n"
        "!《bbb》\n"
        "=ccc\n",
        "!《xxx》《》\n"
        "-\n"
        "=ccc\n",
    },
    {"Replace word before space",
        "!《aaa》 bbb\n",
        "!《xyz》 bbb\n",
        "@1:1x",
        "!《aa》 bbb\n",
        "!《xyz》 bbb\n",
    },
    {"Multiple diffs in one line",
        "=aaa bbb ccc\n",
        "=aaa bbb ccc\n",
        "L@1:5iXXX \x1b",
        "!aaa 《XXX 》bbb ccc\n",
        "!aaa 《》bbb ccc\n",
        "R@1:9iYYY \x1b",
        "!aaa 《XXX 》bbb 《》ccc\n",
        "!aaa 《》bbb 《YYY 》ccc\n",
    },
    {"Japanese word boundary",
        "!あいうえお《漢字》カタカナ\n",
        "!あいうえお《幹事》カタカナ\n",
    },
    {"Symbol word boundary",
        "!foo(《aaa》)\n",
        "!foo(《bbb》)\n",
    },
    {"Delete first line and undo",
        "=aaa\n"
        "=bbb\n",
        "=aaa\n"
        "=bbb\n",
        "d1",
        "-\n"
        "=bbb\n",
        "+aaa\n"
        "=bbb\n",
        "u",
        "=aaa\n"
        "=bbb\n",
        "=aaa\n"
        "=bbb\n",
    },
    {"Insert word at line head",
        "=aaa bbb\n",
        "=aaa bbb\n",
        "L@1:1iXXX \x1b",
        "!《XXX 》aaa bbb\n",
        "!《》aaa bbb\n",
    },
    {"Delete empty line",
        "=aaa\n"
        "=\n"
        "=bbb\n",
        "=aaa\n"
        "=\n"
        "=bbb\n",
        "d2",
        "=aaa\n"
        "-\n"
        "=bbb\n",
        "=aaa\n"
        "+\n"
        "=bbb\n",
    },
    {"Delete space between words",
        "=aa bbb\n",
        "=aa bbb\n",
        "L@1:3x",
        "!《aabbb》\n",
        "!《aa bbb》\n",
    },
    {"Char delete on right and undo redo",
        "=aaa\n"
        "=bbb\n",
        "=aaa\n"
        "=bbb\n",
        "R@1:2x",
        "!《aaa》\n"
        "=bbb\n",
        "!《aa》\n"
        "=bbb\n",
        "Ru",
        "=aaa\n"
        "=bbb\n",
        "=aaa\n"
        "=bbb\n",
        "RU",
        "!《aaa》\n"
        "=bbb\n",
        "!《aa》\n"
        "=bbb\n",
    },
    {"Unequal modify lines (reversed)",
        "!aaa《 》bbb\n"
        "-\n",
        "!aaa《》\n"
        "!bbb\n",
    },
    {"Extra line in middle",
        "=aaa\n+bbb\n=ccc\n",
        "=aaa\n-\n=ccc\n",
    },
    {"Extra lines at head and tail",
        "+aaa\n=bbb\n+ccc\n",
        "-\n=bbb\n-\n",
    },
    {"Blank line vs missing line",
        "=aaa\n+\n=bbb\n",
        "=aaa\n-\n=bbb\n",
    },
    {"Symbol run differs",
        "!a《(》b\n",
        "!a《((》b\n",
    },
    {"Unequal modify lines (3 to 1)",
        "!《aaa》\n!《bbb》\n!《ccc》\n",
        "!《xxx》《》\n-\n-\n",
    },
    {"Insert on right vs longer left (#1426, #1428)",
        "+aaa\n+bbb\n+ccc\n",
        "-\n-\n-\n",
        "R@4:1ia",
        "!《aaa》\n!《bbb》\n!《ccc》\n",
        "!《a》‖《》\n-\n-\n",
        "R@1:2ia",
        "!《aaa》\n!《bbb》\n!《ccc》\n",
        "!《aa》‖《》\n-\n-\n",
    },
    {"Insert at line end keeps peer cursor on same line (#1429)",
        "=abc\n=def\n=ghi\n",
        "=abc\n=def\n=ghi\n",
        "R@2:4ix",
        "=abc\n!《def》‖\n=ghi\n",
        "=abc\n!《defx》‖\n=ghi\n",
    },
    {"Split line with newline and undo",
        "=aaa\n+bbb\n=ccc\n",
        "=aaa\n-\n=ccc\n",
        "R@3:2i\n",
        "=aaa\n!《bbb》\n!《ccc》\n",
        "=aaa\n!《c》\n!‖《cc》\n",
        "Ru",
        "=aaa\n+bbb\n=ccc\n",
        "=aaa\n-\n=ccc\n",
        "RU",
        "=aaa\n!《bbb》\n!《ccc》\n",
        "=aaa\n!《c》\n!《cc》\n",
    },
    {"Insert word at line end",
        "=aaa\n",
        "=aaa\n",
        "R@1:4i XXX\x1b",
        "!aaa‖《》\n",
        "!aaa《 XXX》‖\n",
    },
    {"Insert on left vs longer right (#1426, #1428 reversed)",
        "-\n-\n-\n",
        "+aaa\n+bbb\n+ccc\n",
        "L@4:1ia",
        "!《a》‖《》\n-\n-\n",
        "!《aaa》\n!《bbb》\n!《ccc》\n",
        "L@1:2ia",
        "!《aa》‖《》\n-\n-\n",
        "!《aaa》\n!《bbb》\n!《ccc》\n",
    },
    {"Multi-step edit with dummy lines and undo",
        "=aaa\n=bbb\n=ccc\n",
        "=aaa\n=bbb\n=ccc\n",
        "Ld2",
        "=aaa\n-\n=ccc\n",
        "=aaa\n+bbb\n=ccc\n",
        "L@3:1iX\x1b",
        "=aaa\n!《Xccc》《》\n-\n",
        "=aaa\n!《bbb》\n!《ccc》\n",
        "Lu",
        "=aaa\n-\n=ccc\n",
        "=aaa\n+bbb\n=ccc\n",
        "Lu",
        "=aaa\n=bbb\n=ccc\n",
        "=aaa\n=bbb\n=ccc\n",
    },
    {"Surrogate pair edit and cursor",
        "=a\xF0\x9F\x98\x80" "b\n",
        "=a\xF0\x9F\x98\x80" "b\n",
        "L@1:3iX\x1b",
        "!a\xF0\x9F\x98\x80《X‖b》\n",
        "!a\xF0\x9F\x98\x80《b》\n",
    },
    {"Uneven modify hunk cursor sync and block reflect (#1446)",
        "!《AAA》\n!《BBB》\n=CCC\n!《EEE》\n=GGG\n",
        "!《XXX》《》\n-\n=CCC\n!《FFF》\n=GGG\n",
        "L@3:1",
        "!《AAA》\n!《BBB》\n=‖CCC\n!《EEE》\n=GGG\n",
        "!《XXX》《》\n-\n=‖CCC\n!《FFF》\n=GGG\n",
        "Lb4",
        "!《AAA》\n!《BBB》\n=CCC\n=EEE\n=GGG\n",
        "!《XXX》《》\n-\n=CCC\n=EEE\n=GGG\n",
    },
    {"Apply diff block on uneven modify hunk with padding (#1447)",
        "!《AAA》\n!《BBB》\n",
        "!《XXX》《》\n-\n",
        "Lb1",
        "=AAA\n=BBB\n",
        "=AAA\n=BBB\n",
        "Ru",
        "!《AAA》\n!《BBB》\n",
        "!《XXX》《》\n-\n",
    },
    {"Reflect word from extra modified line opposite padding (#1447)",
        "!《AAA》\n!《BBB》\n",
        "!《XXX》《》\n-\n",
        "Lw2:1",
        "+AAA\n=BBB\n",
        "-\n=BBB\n",
    },
    {"Apply diff block add and delete at tail (#1447)",
        "=AAA\n+BBB\n",
        "=AAA\n-\n",
        "Lb2",
        "=AAA\n=BBB\n",
        "=AAA\n=BBB\n",
        "Ru",
        "=AAA\n+BBB\n",
        "=AAA\n-\n",
        "Rb2",
        "=AAA\n",
        "=AAA\n",
    },
    {"Ex substitute in diff mode uses logical lines and supports undo (#1451)",
        "-\n=keep\n=aaa\n",
        "+xxx\n=keep\n=aaa\n",
        "L:2,2s/^/X/",
        "-\n=keep\n!《Xaaa》\n",
        "+xxx\n=keep\n!《aaa》\n",
        "Lu",
        "-\n=keep\n=aaa\n",
        "+xxx\n=keep\n=aaa\n",
    },
    {"Diff right pane ex, search, and word motions target diffview (#1452)",
        "=one two three\n=alpha beta\n=last line\n",
        "=one two three\n=alpha beta\n=last line\n",
        "Rvw",
        "=one ‖two three\n=alpha beta\n=last line\n",
        "=one ‖two three\n=alpha beta\n=last line\n",
        "Rve",
        "=one tw‖o three\n=alpha beta\n=last line\n",
        "=one tw‖o three\n=alpha beta\n=last line\n",
        "Rvb",
        "=one ‖two three\n=alpha beta\n=last line\n",
        "=one ‖two three\n=alpha beta\n=last line\n",
        "R/beta",
        "=one two three\n=alpha ‖beta\n=last line\n",
        "=one two three\n=alpha ‖beta\n=last line\n",
        "R?one",
        "=‖one two three\n=alpha beta\n=last line\n",
        "=‖one two three\n=alpha beta\n=last line\n",
        "R:3",
        "=one two three\n=alpha beta\n=‖last line\n",
        "=one two three\n=alpha beta\n=‖last line\n",
        "R:s/last/final/",
        "=one two three\n=alpha beta\n!‖《last》 line\n",
        "=one two three\n=alpha beta\n!‖《final》 line\n",
        "R:d",
        "=one two three\n=alpha beta\n+last line\n",
        "=one two three\n=‖alpha beta\n-\n",
    },
    {"Reflect word right-to-left (Rw) and left undo",
        "!aaa 《bbb》 ccc\n",
        "!aaa 《xxx》 ccc\n",
        "Rw1:5",
        "=aaa xxx ccc\n",
        "=aaa xxx ccc\n",
        "Lu",
        "!aaa 《bbb》 ccc\n",
        "!aaa 《xxx》 ccc\n",
    },
    {"Reflect Japanese word (Rw and Lw)",
        "!あいうえお《漢字》カタカナ\n",
        "!あいうえお《幹事》カタカナ\n",
        "Rw1:6",
        "=あいうえお幹事カタカナ\n",
        "=あいうえお幹事カタカナ\n",
        "Lu",
        "!あいうえお《漢字》カタカナ\n",
        "!あいうえお《幹事》カタカナ\n",
        "Lw1:6",
        "=あいうえお漢字カタカナ\n",
        "=あいうえお漢字カタカナ\n",
    },
    {"Reflect word after surrogate pair emoji (Rw and Lw)",
        "!a\xF0\x9F\x98\x80《foo》 b\n",
        "!a\xF0\x9F\x98\x80《bar》 b\n",
        "Rw1:3",
        "=a\xF0\x9F\x98\x80" "bar b\n",
        "=a\xF0\x9F\x98\x80" "bar b\n",
        "Lu",
        "!a\xF0\x9F\x98\x80《foo》 b\n",
        "!a\xF0\x9F\x98\x80《bar》 b\n",
        "Lw1:3",
        "=a\xF0\x9F\x98\x80" "foo b\n",
        "=a\xF0\x9F\x98\x80" "foo b\n",
    },
    {"Jump next/prev diff hunk with ]c and [c",
        "=top\n!《aaa》\n=mid\n!《bbb》\n=end\n",
        "=top\n!《xxx》\n=mid\n!《yyy》\n=end\n",
        "Lv]c",
        "=top\n!‖《aaa》\n=mid\n!《bbb》\n=end\n",
        "=top\n!《xxx》\n=mid\n!《yyy》\n=end\n",
        "Lv]c",
        "=top\n!《aaa》\n=mid\n!‖《bbb》\n=end\n",
        "=top\n!《xxx》\n=mid\n!《yyy》\n=end\n",
        "Lv[c",
        "=top\n!‖《aaa》\n=mid\n!《bbb》\n=end\n",
        "=top\n!《xxx》\n=mid\n!《yyy》\n=end\n",
    },
    {"Jump next/prev diff word with ]w and [w",
        "!one 《two》 three 《four》\n",
        "!one 《TWO》 three 《FOUR》\n",
        "Lv]w",
        "!one ‖《two》 three 《four》\n",
        "!one 《TWO》 three 《FOUR》\n",
        "Lv]w",
        "!one 《two》 three ‖《four》\n",
        "!one 《TWO》 three 《FOUR》\n",
        "Lv[w",
        "!one ‖《two》 three 《four》\n",
        "!one 《TWO》 three 《FOUR》\n",
    },
    {"Diff vi commands dp / do and dP / dO",
        "!one 《two》 three 《four》\n!《aaa》\n",
        "!one 《TWO》 three 《FOUR》\n!《xxx》\n",
        "Lv]wdP",
        "!one two‖ three 《four》\n!《aaa》\n",
        "!one two three 《FOUR》\n!《xxx》\n",
        "Lv]wdO",
        "=one two three FOUR‖\n!《aaa》\n",
        "=one two three FOUR\n!《xxx》\n",
        "Lvj0dp",
        "=one two three FOUR\n=‖aaa\n",
        "=one two three FOUR\n=aaa\n",
        "Ru",
        "=one two three FOUR\n!《aaa》\n",
        "=one two three FOUR\n!《xxx》\n",
        "Lvdo",
        "=one two three FOUR\n=xxx\n",
        "=one two three FOUR\n=xxx\n",
    },
};

int diffCodePointCount(const QString &s)
{
    int n = 0;
    for (int i = 0; i < s.size(); ) {
        i += (i + 1 < s.size() && s[i].isHighSurrogate() && s[i + 1].isLowSurrogate()) ? 2 : 1;
        ++n;
    }
    return n;
}

int diffIndexOfCodePoint(const QString &s, int nth)
{
    int idx = 0;
    for (int k = 0; k < nth && idx < s.size(); ++k)
        idx += (idx + 1 < s.size() && s[idx].isHighSurrogate() && s[idx + 1].isLowSurrogate()) ? 2 : 1;
    return idx;
}

bool diffParseNumber(const QString &text, int &pos, int &value)
{
    const int start = pos;
    while (pos < text.size() && text[pos].isDigit())
        ++pos;
    if (pos == start) return false;
    bool ok = false;
    value = text.mid(start, pos - start).toInt(&ok);
    return ok;
}

QStringList splitDiffRows(const QString &text)
{
    return text.split(QRegularExpression(QStringLiteral("(?<=\\n)")), Qt::SkipEmptyParts);
}

QString diffRowBody(const QString &row)
{
    QString body = row.mid(1);
    if (body.endsWith(u'\n')) body.chop(1);
    return body;
}

struct DiffExpect {
    QString plain;
    QList<QPair<int, int>> ranges;
    QList<int> gaps;
    int cursorCol = -1;
};

bool parseDiffExpect(const QString &rawBody, DiffExpect &out)
{
    out.cursorCol = -1;
    QString body;
    body.reserve(rawBody.size());
    int plainIdx = 0;
    for (int i = 0; i < rawBody.size(); ++i) {
        const QChar c = rawBody[i];
        if (c == u'‖') {
            if (out.cursorCol >= 0) return false;
            out.cursorCol = plainIdx;
        } else {
            body += c;
            if (c != u'《' && c != u'》') ++plainIdx;
        }
    }
    out.plain = body;
    out.plain.remove(u'《');
    out.plain.remove(u'》');
    out.ranges.clear();
    out.gaps.clear();
    int cp = 0;
    int i = 0;
    while (i < body.size()) {
        if (body[i] == u'《') {
            int j = i + 1;
            while (j < body.size() && body[j] != u'》') {
                if (body[j] == u'《') return false;
                ++j;
            }
            if (j >= body.size()) return false;
            const int innerCp = diffCodePointCount(body.mid(i + 1, j - i - 1));
            if (innerCp == 0)
                out.gaps.append(cp);
            else
                out.ranges.append({cp, innerCp});
            cp += innerCp;
            i = j + 1;
        } else if (body[i] == u'》') {
            return false;
        } else {
            i += (i + 1 < body.size() && body[i].isHighSurrogate() && body[i + 1].isLowSurrogate()) ? 2 : 1;
            ++cp;
        }
    }
    return true;
}

QString stripDiffRanges(const QString &body)
{
    QString out;
    bool in = false;
    for (int i = 0; i < body.size(); ++i) {
        if (body[i] == u'《')
            in = true;
        else if (body[i] == u'》')
            in = false;
        else if (!in && body[i] != u'‖')
            out += body[i];
    }
    return out;
}

bool lintDiffPair(const QString &leftText, const QString &rightText, QString &error)
{
    if (leftText.count(u'‖') > 1 || rightText.count(u'‖') > 1) {
        error = QStringLiteral("multiple ‖ cursor markers");
        return false;
    }
    const auto lrows = splitDiffRows(leftText);
    const auto rrows = splitDiffRows(rightText);
    if (lrows.size() != rrows.size()) {
        error = QStringLiteral("left/right line counts differ");
        return false;
    }
    auto isMarker = [](QChar c) { return c == u'=' || c == u'+' || c == u'!' || c == u'-'; };
    for (int r = 0; r < lrows.size(); ++r) {
        const QChar lm = lrows[r][0], rm = rrows[r][0];
        if (!isMarker(lm) || !isMarker(rm)) {
            error = QStringLiteral("bad line marker at row %1").arg(r + 1);
            return false;
        }
        const bool pairOK = (lm == u'+' && rm == u'-') || (lm == u'-' && rm == u'+')
            || (lm == u'!' && rm == u'!') || (lm == u'=' && rm == u'=')
            || (lm == u'!' && rm == u'-') || (lm == u'-' && rm == u'!');
        if (!pairOK) {
            error = QStringLiteral("marker mismatch at row %1").arg(r + 1);
            return false;
        }
        const QString lbody = diffRowBody(lrows[r]);
        const QString rbody = diffRowBody(rrows[r]);
        if ((lm == u'-' && !lbody.isEmpty()) || (rm == u'-' && !rbody.isEmpty())) {
            error = QStringLiteral("dummy line has text at row %1").arg(r + 1);
            return false;
        }
        if (lm == u'=') {
            if (lbody.contains(u'《') || lbody.contains(u'》') || rbody.contains(u'《') || rbody.contains(u'》')) {
                error = QStringLiteral("《》 on = line at row %1").arg(r + 1);
                return false;
            }
            QString lp = lbody, rp = rbody;
            lp.remove(u'‖');
            rp.remove(u'‖');
            if (lp != rp) {
                error = QStringLiteral("= lines differ at row %1").arg(r + 1);
                return false;
            }
        }
        if ((lm == u'+' && (lbody.contains(u'《') || lbody.contains(u'》')))
            || (rm == u'+' && (rbody.contains(u'《') || rbody.contains(u'》')))) {
            error = QStringLiteral("《》 on + line at row %1").arg(r + 1);
            return false;
        }
        if (lm == u'!' || rm == u'!') {
            DiffExpect le, re;
            if (!parseDiffExpect(lbody, le) || !parseDiffExpect(rbody, re)) {
                error = QStringLiteral("bad 《》 pairing at row %1").arg(r + 1);
                return false;
            }
            if (lm == u'!' && rm == u'!') {
                if (le.plain == re.plain) {
                    error = QStringLiteral("! lines have identical text at row %1").arg(r + 1);
                    return false;
                }
                if (le.ranges.isEmpty() && le.gaps.isEmpty() && re.ranges.isEmpty() && re.gaps.isEmpty()) {
                    error = QStringLiteral("! line without ranges or gaps at row %1").arg(r + 1);
                    return false;
                }
            }
        }
    }
    auto isHunkRow = [](QChar lm, QChar rm) {
        return (lm == u'!' && rm == u'!') || (lm == u'!' && rm == u'-') || (lm == u'-' && rm == u'!');
    };
    for (int r = 0; r < lrows.size();) {
        if (!isHunkRow(lrows[r][0], rrows[r][0])) { ++r; continue; }
        const int start = r;
        QString lCommon, rCommon;
        while (r < lrows.size() && isHunkRow(lrows[r][0], rrows[r][0])) {
            lCommon += stripDiffRanges(diffRowBody(lrows[r]));
            rCommon += stripDiffRanges(diffRowBody(rrows[r]));
            ++r;
        }
        if (lCommon != rCommon) {
            error = QStringLiteral("common parts of ! lines differ at row %1").arg(start + 1);
            return false;
        }
    }
    return true;
}

//	折り返し継続段を除いた「論理表示行」一覧（各要素は m_diffRows 内のインデックス）
QVector<int> collectLogicalDiffRows(const TextEdit *edit)
{
    QVector<int> out;
    const auto &rows = edit->diffRows();
    for (int r = 0; r < rows.size(); ++r) {
        if (rows[r].line < 0 || rows[r].seg == 0)
            out.append(r);
    }
    return out;
}

QString lineTextOf(const TextDocument *doc, int ln)
{
    QString s = doc->findBlockByNumber(ln).text();
    if (s.endsWith(QChar('\n'))) s.chop(1);
    if (s.endsWith(QChar('\r'))) s.chop(1);
    return s;
}

void setDiffTestText(TextEdit *edit, const QString &text)
{
    const auto lst = splitDiffRows(text);
    QString plain;
    int curPos = 0;
    bool hasCursor = false;
    for (const auto &t : lst) {
        if (!t.startsWith(u'-')) {
            QString t2 = t.mid(1);
            t2.remove(u'《');
            t2.remove(u'》');
            const int cix = static_cast<int>(t2.indexOf(u'‖'));
            if (cix >= 0) {
                curPos = static_cast<int>(plain.size()) + cix;
                hasCursor = true;
                t2.remove(u'‖');
            }
            plain += t2;
        }
    }
    edit->setPlainText(plain);
    TextCursor cur = edit->textCursor();
    cur.setPosition(hasCursor ? curPos : 0);
    edit->setTextCursor(cur);
}

QString dumpDiffSide(const TextEdit *edit)
{
    const TextDocument *doc = edit->document();
    const ViewLineMgr &mgr = doc->lineMgr();
    const TextCursor cur = edit->textCursor();
    const int curLn = mgr.lineAtPos(cur.position());
    const int curCol = static_cast<int>(cur.position() - mgr.lineStartPos(curLn));
    const auto &rows = edit->diffRows();
    const auto &infos = edit->diffLineInfos();
    QVector<int> lrows = collectLogicalDiffRows(edit);
    if (lrows.size() > 1) {
        const DiffDisplayRow &lastRow = rows[lrows.back()];
        if (lastRow.line >= 0 && lastRow.flag == DIFF_NONE && lineTextOf(doc, lastRow.line).isEmpty())
            lrows.removeLast();
    }
    QString out;
    for (int rIdx : lrows) {
        const DiffDisplayRow &row = rows[rIdx];
        if (row.line < 0) {
            out += QStringLiteral("-\n");
            continue;
        }
        const QString text = lineTextOf(doc, row.line);
        const QChar marker = (row.flag == DIFF_NONE) ? u'=' : (row.flag == DIFF_MODIFIED ? u'!' : u'+');
        const int cursorAt = (row.line == curLn) ? qBound(0, curCol, static_cast<int>(text.size())) : -1;
        if (marker != u'!') {
            QString t = text;
            if (cursorAt >= 0)
                t.insert(cursorAt, u'‖');
            out += marker + t + QChar('\n');
            continue;
        }
        QList<QPair<int, int>> ranges;
        QList<int> gaps;
        if (row.line < infos.size()) {
            const int textLen = static_cast<int>(text.size());
            for (const auto &r : infos[row.line].ranges) {
                const int s = qMin(r.start, textLen);
                const int e = qMin(r.start + r.length, textLen);
                ranges.append({s, e - s});
            }
            for (int g : infos[row.line].gaps)
                gaps.append(qMin(g, textLen));
        }
        QString annotated;
        int ri = 0, gi = 0, openEnd = -1;
        for (int pos = 0; pos <= text.size(); ++pos) {
            if (openEnd == pos) {
                annotated += u'》';
                openEnd = -1;
            }
            if (cursorAt == pos)
                annotated += u'‖';
            while (gi < gaps.size() && gaps[gi] == pos) {
                annotated += QStringLiteral("《》");
                ++gi;
            }
            if (ri < ranges.size() && ranges[ri].first == pos) {
                annotated += u'《';
                openEnd = pos + ranges[ri].second;
                ++ri;
            }
            if (pos < text.size())
                annotated += text[pos];
        }
        if (openEnd >= 0)
            annotated += u'》';
        out += marker + annotated + QChar('\n');
    }
    return out;
}
} // namespace

void MainWindow::onAction_TestDiff()
{
    onNewTab();
    QWidget *tab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr;
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 4)
        return;
    TextEdit *editor = textEditAt(m_tabWidget->currentIndex());
    TextEdit *diffview = diffEditAt(m_tabWidget->currentIndex());
    if (!editor || !diffview)
        return;

    if (m_actDiffMode && !m_actDiffMode->isChecked())
        m_actDiffMode->setChecked(true);
    QCoreApplication::processEvents();

    do_output(QStringLiteral("\nTest diff...\n"));
    int total_tested = 0;
    int total_failed = 0;

    auto testDiffSide = [&](const TextEdit *ed, const QString &expectedText) -> bool {
        const TextDocument *doc = ed->document();
        const ViewLineMgr &mgr = doc->lineMgr();
        const auto &rows = ed->diffRows();
        const auto &infos = ed->diffLineInfos();
        const QVector<int> lrows = collectLogicalDiffRows(ed);
        const auto lst = splitDiffRows(expectedText);
        int expectedCursorRow = -1, expectedCursorCol = -1;
        int ri = 0;
        for (const auto &t : lst) {
            if (ri >= lrows.size()) {
                do_output(QStringLiteral("\n[FAILED #%1] Unexpected end of document (fewer rows than expected)\n").arg(++total_failed));
                return false;
            }
            const DiffDisplayRow &row = rows[lrows[ri]];
            const QChar marker = t[0];
            DiffExpect exp;
            parseDiffExpect(diffRowBody(t), exp);
            if (exp.cursorCol >= 0) {
                expectedCursorRow = ri;
                expectedCursorCol = exp.cursorCol;
            }
            if (marker == u'-') {
                if (row.line >= 0) {
                    do_output(QStringLiteral("\n[FAILED #%1] Expected row %2 to be a dummy line\n").arg(++total_failed).arg(ri));
                    return false;
                }
            } else {
                if (row.line < 0) {
                    do_output(QStringLiteral("\n[FAILED #%1] Expected row %2 NOT to be a dummy line\n").arg(++total_failed).arg(ri));
                    return false;
                }
                const QString actualText = lineTextOf(doc, row.line);
                if (actualText != exp.plain) {
                    do_output(QStringLiteral("\n[FAILED #%1] Row %2 text mismatch: expected '%3', got '%4'\n")
                                  .arg(++total_failed).arg(ri).arg(exp.plain, actualText));
                    return false;
                }
                const uchar expectedFlag = (marker == u'=') ? DIFF_NONE : (marker == u'+' ? DIFF_ADDED : DIFF_MODIFIED);
                if (row.flag != expectedFlag) {
                    do_output(QStringLiteral("\n[FAILED #%1] Row %2 diff state mismatch: expected %3, got %4\n")
                                  .arg(++total_failed).arg(ri).arg(expectedFlag).arg(row.flag));
                    return false;
                }
                if (marker == u'!') {
                    QList<QPair<int, int>> expRanges;
                    for (const auto &r : exp.ranges) {
                        const int s = diffIndexOfCodePoint(exp.plain, r.first);
                        expRanges.append({s, diffIndexOfCodePoint(exp.plain, r.first + r.second) - s});
                    }
                    QList<int> expGaps;
                    for (int g : exp.gaps)
                        expGaps.append(diffIndexOfCodePoint(exp.plain, g));
                    QList<QPair<int, int>> actRanges;
                    QList<int> actGaps;
                    if (row.line < infos.size()) {
                        const int textLen = static_cast<int>(actualText.size());
                        for (const auto &r : infos[row.line].ranges) {
                            const int s = qMin(r.start, textLen);
                            const int e = qMin(r.start + r.length, textLen);
                            actRanges.append({s, e - s});
                        }
                        for (int g : infos[row.line].gaps)
                            actGaps.append(qMin(g, textLen));
                    }
                    auto mergeAdjacent = [](QList<QPair<int, int>> ranges) {
                        QList<QPair<int, int>> merged;
                        for (const auto &r : ranges) {
                            if (!merged.isEmpty() && merged.last().first + merged.last().second == r.first)
                                merged.last().second += r.second;
                            else
                                merged.append(r);
                        }
                        return merged;
                    };
                    auto actMerged = mergeAdjacent(actRanges);
                    QList<QPair<int, int>> actRangesCmp;
                    for (const auto &r : actMerged) {
                        if (r.second == 0) {
                            if (!actGaps.contains(r.first)) actGaps.append(r.first);
                        } else {
                            actRangesCmp.append(r);
                        }
                    }
                    std::sort(actGaps.begin(), actGaps.end());
                    if (actRangesCmp != mergeAdjacent(expRanges) || actGaps != expGaps) {
                        do_output(QStringLiteral("\n[FAILED #%1] Row %2 word ranges/gaps mismatch\n").arg(++total_failed).arg(ri));
                        return false;
                    }
                }
            }
            ++ri;
        }
        if (ri < lrows.size()) {
            const DiffDisplayRow &trailRow = rows[lrows[ri]];
            const bool isTrailingEmptyOnly = (ri + 1 == lrows.size())
                && ((trailRow.line >= 0 && trailRow.flag == DIFF_NONE && lineTextOf(doc, trailRow.line).isEmpty())
                    || (trailRow.line < 0 && trailRow.flag == DIFF_PADDING));
            if (!isTrailingEmptyOnly) {
                const int ln = rows[lrows[ri]].line;
                do_output(QStringLiteral("\n[FAILED #%1] Extra unexpected row %2 ('%3')\n")
                              .arg(++total_failed).arg(ri).arg(ln >= 0 ? lineTextOf(doc, ln) : QStringLiteral("<dummy>")));
                return false;
            }
        }
        if (expectedCursorRow >= 0 && expectedCursorRow < lrows.size()) {
            const int expLn = rows[lrows[expectedCursorRow]].line;
            const TextCursor cur = ed->textCursor();
            const int actLn = mgr.lineAtPos(cur.position());
            const int actCol = static_cast<int>(cur.position() - mgr.lineStartPos(actLn));
            if (actLn != expLn || actCol != expectedCursorCol) {
                do_output(QStringLiteral("\n[FAILED #%1] Cursor position mismatch: expected (line %2, col %3), got (line %4, col %5)\n")
                              .arg(++total_failed).arg(expLn).arg(expectedCursorCol).arg(actLn).arg(actCol));
                return false;
            }
        }
        return true;
    };

    auto runDiffAction = [&](const QString &act, QString &error) -> bool {
        if (act.isEmpty()) return true;
        TextEdit *ptr = editor;
        bool isRight = false;
        int i = 0;
        if (act[0] == u'L') {
            ++i;
        } else if (act[0] == u'R') {
            ptr = diffview;
            isRight = true;
            ++i;
        }
        if (i >= act.size()) {
            error = QStringLiteral("no command");
            return false;
        }
        TextDocument *doc = ptr->document();
        const ViewLineMgr &mgr = doc->lineMgr();
        const QChar ch = act[i];

        if (ch == u':') {
            ViEngine::ExCallbacks cb;
            cb.showStatus = [](const QString &) {};
            cb.showOutput = [](const QString &) {};
            ptr->viEngine()->executeExCommand(ptr, act.mid(i + 1), cb);
            return true;
        }
        if (ch == u'/' || ch == u'?') {
            ptr->viEngine()->search(ptr, act.mid(i + 1), ch == u'/');
            return true;
        }
        if (ch == u'v' && i + 1 < act.size()) {
            const bool wasVi = ptr->viEngine()->isEnabled();
            ptr->setViEnabled(true);
            ptr->viEngine()->setMode(ViMode::Normal, ptr);
            for (int k = i + 1; k < act.size(); ++k) {
                const QChar c = act[k];
                if (c == QChar('\n')) {
                    QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
                    ptr->replayKeyEvent(&ev);
                } else if (c == QChar(0x1b)) {
                    QKeyEvent ev(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, QString());
                    ptr->replayKeyEvent(&ev);
                } else {
                    const int k = (c.unicode() < 0x80) ? c.toUpper().unicode() : 0;
                    QKeyEvent ev(QEvent::KeyPress, k, Qt::NoModifier, QString(c));
                    ptr->replayKeyEvent(&ev);
                }
            }
            ptr->setViEnabled(wasVi);
            return true;
        }

        const QVector<int> lrows = collectLogicalDiffRows(ptr);
        const auto &rows = ptr->diffRows();
        auto resolveLine = [&](int dispLine1Based, int &outDispRow, int &outLogLine, bool allowTailEmpty) -> bool {
            if (dispLine1Based < 1) return false;
            if (dispLine1Based <= lrows.size()) {
                outDispRow = lrows[dispLine1Based - 1];
                outLogLine = rows[outDispRow].line;
                return true;
            }
            if (allowTailEmpty && dispLine1Based == lrows.size() + 1) {
                outDispRow = -1;
                outLogLine = qMax(0, mgr.lineCount() - 1);
                return true;
            }
            return false;
        };

        if (ch == u'@') {
            ++i;
            int line = 0, col = 0;
            if (!diffParseNumber(act, i, line) || i >= act.size() || act[i] != u':') {
                error = QStringLiteral("bad @line:col");
                return false;
            }
            ++i;
            if (!diffParseNumber(act, i, col)) {
                error = QStringLiteral("bad @line:col");
                return false;
            }
            const QChar cmd = (i < act.size()) ? act[i] : QChar();
            if (!cmd.isNull() && cmd != u'x' && cmd != u'i') {
                error = QStringLiteral("@ must be followed by x or i");
                return false;
            }
            if (!cmd.isNull()) ++i;
            int dispRow = -1, ln = -1;
            if (!resolveLine(line, dispRow, ln, true)) {
                error = QStringLiteral("line out of range");
                return false;
            }
            if (ln < 0) {
                error = QStringLiteral("dummy line");
                return false;
            }
            const QString lineText = lineTextOf(doc, ln);
            const int nChars = diffCodePointCount(lineText);
            if (col < 1 || col > nChars + 1) {
                error = QStringLiteral("column out of range");
                return false;
            }
            const int utf16Col = diffIndexOfCodePoint(lineText, col - 1);
            const int docPos = static_cast<int>(mgr.lineStartPos(ln)) + utf16Col;
            if (cmd.isNull()) {
                TextCursor c = ptr->textCursor();
                c.setPosition(docPos);
                ptr->setTextCursor(c);
                return true;
            }
            if (cmd == u'x') {
                if (i != act.size()) {
                    error = QStringLiteral("trailing characters after x");
                    return false;
                }
                if (col == nChars + 1) {
                    error = QStringLiteral("no character at line end");
                    return false;
                }
                const int nextUtf16 = diffIndexOfCodePoint(lineText, col);
                ptr->applyPreviewEdit(docPos, docPos + (nextUtf16 - utf16Col), QString());
            } else {
                QString ins = act.mid(i);
                const int escIx = static_cast<int>(ins.indexOf(QChar(0x1b)));
                if (escIx >= 0)
                    ins = ins.left(escIx);
                ptr->applyRawEdit(docPos, docPos, ins);
            }
            return true;
        }
        if (ch == u'd' || ch == u'J') {
            ++i;
            int line = 0;
            if (!diffParseNumber(act, i, line) || i != act.size()) {
                error = QStringLiteral("bad line number");
                return false;
            }
            int dispRow = -1, ln = -1;
            if (!resolveLine(line, dispRow, ln, false)) {
                error = QStringLiteral("line out of range");
                return false;
            }
            if (ln < 0) {
                error = QStringLiteral("dummy line");
                return false;
            }
            if (ch == u'd') {
                TextDocument::pos_t start = mgr.lineStartPos(ln);
                TextDocument::pos_t end = mgr.lineEndPos(ln);
                if (ln + 1 < mgr.lineCount())
                    end = mgr.lineStartPos(ln + 1);
                else if (ln > 0)
                    start = mgr.lineEndPos(ln - 1);
                ptr->applyPreviewEdit(static_cast<int>(start), static_cast<int>(end), QString());
            } else {
                if (ln + 1 >= mgr.lineCount()) {
                    error = QStringLiteral("no next line to join");
                    return false;
                }
                const QString curText = lineTextOf(doc, ln);
                const QString nextText = lineTextOf(doc, ln + 1);
                int trailing = 0;
                while (trailing < curText.size() && (curText[curText.size() - 1 - trailing] == u' ' || curText[curText.size() - 1 - trailing] == u'\t'))
                    ++trailing;
                int leading = 0;
                while (leading < nextText.size() && (nextText[leading] == u' ' || nextText[leading] == u'\t'))
                    ++leading;
                const bool needsSpace = curText.size() != trailing && nextText.size() != leading && nextText[leading] != u')';
                const int delStart = static_cast<int>(mgr.lineStartPos(ln)) + static_cast<int>(curText.size()) - trailing;
                const int delEnd = static_cast<int>(mgr.lineStartPos(ln + 1)) + leading;
                ptr->applyPreviewEdit(delStart, delEnd, needsSpace ? QStringLiteral(" ") : QString());
            }
            return true;
        }
        if (ch == u'b') {
            ++i;
            int line = 0;
            if (!diffParseNumber(act, i, line) || i != act.size()) {
                error = QStringLiteral("bad line number");
                return false;
            }
            int dispRow = -1, ln = -1;
            if (!resolveLine(line, dispRow, ln, false)) {
                error = QStringLiteral("line out of range");
                return false;
            }
            applyDiffHunk(splitter, isRight, dispRow);
            return true;
        }
        if (ch == u'w') {
            ++i;
            int line = 0, col = 0;
            if (!diffParseNumber(act, i, line) || i >= act.size() || act[i] != u':') {
                error = QStringLiteral("bad w line:col");
                return false;
            }
            ++i;
            if (!diffParseNumber(act, i, col) || i != act.size()) {
                error = QStringLiteral("bad w line:col");
                return false;
            }
            int dispRow = -1, ln = -1;
            if (!resolveLine(line, dispRow, ln, false)) {
                error = QStringLiteral("line out of range");
                return false;
            }
            if (ln < 0) {
                error = QStringLiteral("dummy line");
                return false;
            }
            const QString lineText = lineTextOf(doc, ln);
            const int posInLine = diffIndexOfCodePoint(lineText, col - 1);
            const auto &infos = ptr->diffLineInfos();
            if (ln >= infos.size() || infos[ln].ranges.isEmpty()) {
                error = QStringLiteral("no word diff data on line");
                return false;
            }
            for (int ri = 0; ri < infos[ln].ranges.size(); ++ri) {
                const auto &r = infos[ln].ranges[ri];
                if (posInLine >= r.start && posInLine < r.start + r.length) {
                    reflectDiffWord(splitter, isRight, ln, ri);
                    return true;
                }
            }
            error = QStringLiteral("no word diff range at column");
            return false;
        }
        if (ch == u'u' || ch == u'U') {
            if (i + 1 != act.size()) {
                error = QStringLiteral("trailing characters");
                return false;
            }
            if (ch == u'u') ptr->undo();
            else ptr->redo();
            return true;
        }
        error = QStringLiteral("unknown action format");
        return false;
    };

    for (const auto &tc : g_diffTestCase) {
        QString lintError;
        bool lintOK = tc.size() >= 3 && (tc.size() - 3) % 3 == 0;
        int lintStep = -1;
        if (!lintOK)
            lintError = QStringLiteral("malformed test case (item count)");
        for (int s = 0; lintOK && s * 3 + 2 < tc.size(); ++s) {
            if (!lintDiffPair(tc[s * 3 + 1], tc[s * 3 + 2], lintError)) {
                lintOK = false;
                lintStep = s;
            }
        }
        if (!lintOK) {
            ++total_tested;
            do_output(QStringLiteral("\n%1:\n[FAILED #%2] lint: %3\n")
                          .arg(tc.isEmpty() ? QStringLiteral("(unnamed)") : tc[0])
                          .arg(++total_failed).arg(lintError));
            if (lintStep >= 0) {
                do_output(QStringLiteral("Expected state (left):\n") + tc[lintStep * 3 + 1]);
                do_output(QStringLiteral("Expected state (right):\n") + tc[lintStep * 3 + 2]);
            }
            continue;
        }
        for (int i = 0; i < tc.size();) {
            ++total_tested;
            bool acted = false;
            bool actedRight = false;
            if (i == 0) {
                do_output(QStringLiteral("\n") + tc[0]);
                setDiffTestText(editor, tc[++i]);
                setDiffTestText(diffview, tc[++i]);
                ++i;
            } else {
                QString error;
                acted = true;
                actedRight = tc[i].startsWith(u'R');
                (actedRight ? diffview : editor)->setFocus();
                if (!runDiffAction(tc[i], error)) {
                    do_output(QStringLiteral("\n[FAILED #%1] invalid action \"%2\": %3\n")
                                  .arg(++total_failed).arg(tc[i], error));
                    break;
                }
                i += 3;
            }
            do_output(QStringLiteral("."));
            if (m_diffTimer)
                m_diffTimer->stop();
            recomputeDiffForTab(splitter);
            if (acted)
                syncDiffPeerCursor(actedRight ? diffview : editor, actedRight ? editor : diffview);
            QCoreApplication::processEvents();
            bool ok = testDiffSide(editor, tc[i - 2]);
            if (ok)
                ok = testDiffSide(diffview, tc[i - 1]);
            if (!ok) {
                do_output(QStringLiteral("\nExpected state (left):\n") + tc[i - 2]);
                do_output(QStringLiteral("Expected state (right):\n") + tc[i - 1]);
                do_output(QStringLiteral("\nActual state (left):\n") + dumpDiffSide(editor));
                do_output(QStringLiteral("Actual state (right):\n") + dumpDiffSide(diffview));
                break;
            }
        }
    }

    editor->document()->setModified(false);
    diffview->document()->setModified(false);
    updateTabTitle(tab);
    if (total_failed == 0 && m_tabWidget) {
        const int tabIdx = m_tabWidget->indexOf(tab);
        if (tabIdx >= 0)
            closeTabForce(tabIdx);
    }

    const double successRate = total_tested > 0 ? (100.0 - total_failed * 100.0 / total_tested) : 0.0;
    const QString mess = QStringLiteral("\n\nTotal: %1 failed / %2 tested. (Success:%3%)\n")
                             .arg(total_failed).arg(total_tested).arg(successRate, 0, 'f', 1);
    statusBar()->showMessage(mess.trimmed());
    do_output(mess);
}

//----------------------------------------------------------------------
//	カーソル同期テスト（v0.3 AutoTest.cpp 移植）
//----------------------------------------------------------------------
namespace {
struct SyncTestCase {
    QString m_name;			//	テスト名
    QString m_initialText;	//	初期テキスト（'‖' がカーソル位置）
    QString m_previewText;	//	EtoP 同期結果
    QString m_editorText;	//	PtoE 同期結果
};

const QList<SyncTestCase> g_syncTestCase = {
    {"Basic", "‖Hello\n", "‖Hello\n", "‖Hello\n"},
    {"Basic > line tail", "Hello‖\n", "Hello‖\n", "Hello‖\n"},
    {"Bold・中間", "ab **bo‖ld** cd\n", "ab bo‖ld cd\n", "ab **bo‖ld** cd\n"},
    {"Bold・開始内側", "ab **‖bold** cd\n", "ab ‖bold cd\n", "ab **‖bold** cd\n"},
    {"Bold・末尾内側", "ab **bold‖** cd\n", "ab bold‖ cd\n", "ab **bold‖** cd\n"},
    {"Bold・行頭", "**‖bold**\n", "‖bold\n", "**‖bold**\n"},
    {"Bold・直前", "ab ‖**bold** cd\n", "ab ‖bold cd\n", ""},
    {"Bold・直後", "ab **bold**‖ cd\n", "ab bold‖ cd\n", "ab **bold‖** cd\n"},
    {"Bold・全体選択", "ab **《bold‖》** cd\n", "ab 《bold‖》 cd\n", "ab **《bold‖》** cd\n"},
    {"Bold・先頭から選択", "ab **《bold** cd‖》 ef\n", "ab 《bold cd‖》 ef\n", "ab **《bold** cd‖》 ef\n"},
    {"Bold・末尾まで選択", "a《b **bold‖》** cd\n", "a《b bold‖》 cd\n", "a《b **bold‖》** cd\n"},
    {"行末空白・空白直前", "ab‖ \ndef\n", "ab‖ \ndef\n", "ab‖ \ndef\n"},
    {"行末空白・空白直後", "ab ‖\ndef\n", "ab ‖\ndef\n", "ab ‖\ndef\n"},
    {"List・1項目先頭", "- ‖hoge\n- fuga\n", "‖hoge\nfuga\n", "- ‖hoge\n- fuga\n"},
    {"List・1項目中間", "- ho‖ge\n- fuga\n", "ho‖ge\nfuga\n", "- ho‖ge\n- fuga\n"},
    {"List・2項目先頭", "- hoge\n- ‖fuga\n", "hoge\n‖fuga\n", "- hoge\n- ‖fuga\n"},
    {"List・2項目末尾", "- hoge\n- fuga‖\n", "hoge\nfuga‖\n", "- hoge\n- fuga‖\n"},
    {"List・継続行 直前項目", "- ho‖ge\nここが継続行\n- fuga\n", "ho‖ge\nここが継続行\nfuga\n", "- ho‖ge\nここが継続行\n- fuga\n"},
    {"List・継続行 先頭", "- hoge\n‖ここが継続行\n- fuga\n", "hoge\n‖ここが継続行\nfuga\n", "- hoge\n‖ここが継続行\n- fuga\n"},
    {"List・継続行 中間", "- hoge\nここが継‖続行\n- fuga\n", "hoge\nここが継‖続行\nfuga\n", "- hoge\nここが継‖続行\n- fuga\n"},
    {"List・継続行 次項目", "- hoge\nここが継続行\n- ‖fuga\n", "hoge\nここが継続行\n‖fuga\n", "- hoge\nここが継続行\n- ‖fuga\n"},
    {"List・Bold全体選択", "- **《bold‖》** cd\n", "《bold‖》 cd\n", "- **《bold‖》** cd\n"},
    {"List・Bold直後", "- **bold**‖ cd\n", "bold‖ cd\n", "- **bold‖** cd\n"},
    {"List・2行目 先頭", "- hoge\n‖-fuga\n", "hoge\n‖-fuga\n", "- hoge\n‖-fuga\n"},
    {"List・2行目 -直後", "- hoge\n-‖fuga\n", "hoge\n-‖fuga\n", "- hoge\n-‖fuga\n"},
    {"List・2行目 f直後", "- hoge\n-f‖uga\n", "hoge\n-f‖uga\n", "- hoge\n-f‖uga\n"},
    {"List・2行目 u直後", "- hoge\n-fu‖ga\n", "hoge\n-fu‖ga\n", "- hoge\n-fu‖ga\n"},
    {"List・2行目 末尾", "- hoge\n-fuga‖\n", "hoge\n-fuga‖\n", "- hoge\n-fuga‖\n"},
    {"Heading・空白0・行頭", "‖## hoge\n", "‖hoge\n", "## ‖hoge\n"},
    {"Heading・空白0・先頭", "## ‖hoge\n", "‖hoge\n", "## ‖hoge\n"},
    {"Heading・空白0・中間", "## ho‖ge\n", "ho‖ge\n", "## ho‖ge\n"},
    {"Heading・空白0・末尾", "## hoge‖\n", "hoge‖\n", "## hoge‖\n"},
    {"Heading・空白1・行頭", "‖ ## hoge\n", "‖hoge\n", " ## ‖hoge\n"},
    {"Heading・空白1・先頭", " ## ‖hoge\n", "‖hoge\n", " ## ‖hoge\n"},
    {"Heading・空白1・中間", " ## ho‖ge\n", "ho‖ge\n", " ## ho‖ge\n"},
    {"Heading・空白1・末尾", " ## hoge‖\n", "hoge‖\n", " ## hoge‖\n"},
    {"Heading・空白2・行頭", "‖  ## hoge\n", "‖hoge\n", "  ## ‖hoge\n"},
    {"Heading・空白2・先頭", "  ## ‖hoge\n", "‖hoge\n", "  ## ‖hoge\n"},
    {"Heading・空白2・中間", "  ## ho‖ge\n", "ho‖ge\n", "  ## ho‖ge\n"},
    {"Heading・空白2・末尾", "  ## hoge‖\n", "hoge‖\n", "  ## hoge‖\n"},
    {"Heading・空白3・行頭", "‖   ## hoge\n", "‖hoge\n", "   ## ‖hoge\n"},
    {"Heading・空白3・先頭", "   ## ‖hoge\n", "‖hoge\n", "   ## ‖hoge\n"},
    {"Heading・空白3・中間", "   ## ho‖ge\n", "ho‖ge\n", "   ## ho‖ge\n"},
    {"Heading・空白3・末尾", "   ## hoge‖\n", "hoge‖\n", "   ## hoge‖\n"},
    {"Heading・空白4・行頭", "‖    ## hoge\n", "‖    ## hoge\n", "‖    ## hoge\n"},
    {"Heading・空白4・先頭", "    ## ‖hoge\n", "    ## ‖hoge\n", "    ## ‖hoge\n"},
    {"Heading・空白4・中間", "    ## ho‖ge\n", "    ## ho‖ge\n", "    ## ho‖ge\n"},
    {"Heading・空白4・末尾", "    ## hoge‖\n", "    ## hoge‖\n", "    ## hoge‖\n"},
    //	逆方向選択（‖...《）の EtoP / PtoE 同期
    {"逆方向選択・プレーン", "a‖bc《d\n", "a‖bc《d\n", "a‖bc《d\n"},
    {"逆方向選択・Bold全体", "ab **‖bold《** cd\n", "ab ‖bold《 cd\n", "ab **‖bold《** cd\n"},
    {"逆方向選択・Bold跨ぎ", "a‖b **bold** c《d\n", "a‖b bold c《d\n", "a‖b **bold** c《d\n"},
    //	v0.3 では NPTF だった f*u**ga ケース（v0.4 で検証）
    {"f*u**ga・先頭", "‖f*u**ga\n", "‖f*u**ga\n", "‖f*u**ga\n"},
    {"f*u**ga・f直後", "f‖*u**ga\n", "f‖*u**ga\n", "f‖*u**ga\n"},
    {"f*u**ga・u直前", "f*‖u**ga\n", "f*‖u**ga\n", "f*‖u**ga\n"},
    {"f*u**ga・u直後", "f*u‖**ga\n", "f*u‖**ga\n", "f*u‖**ga\n"},
    {"f*u**ga・**の間", "f*u*‖*ga\n", "f*u*‖*ga\n", "f*u*‖*ga\n"},
    {"f*u**ga・g直前", "f*u**‖ga\n", "f*u**‖ga\n", "f*u**‖ga\n"},
    {"f*u**ga・末尾", "f*u**ga‖\n", "f*u**ga‖\n", "f*u**ga‖\n"},
    //	拡張記法（:br:・ルビ・途中コメント・HTML実体参照）
    {":br:・直前", "ab‖:br:cd\n", "ab‖\u2028cd\n", "ab‖:br:cd\n"},
    {":br:・直後", "ab:br:‖cd\n", "ab\u2028‖cd\n", "ab:br:‖cd\n"},
    {"Ruby・{漢字|ルビ} 中間", "ab {漢‖字|かんじ} cd\n", "ab 漢‖字 cd\n", "ab {漢‖字|かんじ} cd\n"},
    {"インラインコード・中間", "ab `co‖de` cd\n", "ab co‖de cd\n", "ab `co‖de` cd\n"},
    {"打ち消し線・中間", "ab ~~st‖rike~~ cd\n", "ab st‖rike cd\n", "ab ~~st‖rike~~ cd\n"},
    {"HTML実体参照・直後", "a &amp;‖ b\n", "a &‖ b\n", "a &amp;‖ b\n"},
};

static QString syncRemoveCursor(const QString &src, int &pos, int &anchor)
{
    QString dst;
    int p = 0;
    pos = 0;
    anchor = -1;
    for (const QChar ch : src) {
        if (ch == u'‖') {
            pos = p;
            if (anchor == pos) anchor = -1;
        } else if (ch == u'《') {
            anchor = p;
        } else if (ch == u'》') {
            if (anchor < 0) {
                anchor = p - 1;
                if (anchor > 0 && dst[anchor].isLowSurrogate() && dst[anchor - 1].isHighSurrogate())
                    --anchor;
            }
        } else {
            dst += ch;
            ++p;
        }
    }
    return dst;
}

static QString syncFormatWithCursor(QString text, int pos, int anchor, bool trimTail)
{
    if (trimTail && text.endsWith(QStringLiteral("\n\n")) && qMax(pos, anchor) <= static_cast<int>(text.size()) - 2)
        text = text.left(text.size() - 1);
    pos = qBound(0, pos, static_cast<int>(text.size()));
    if (anchor < 0 || anchor == pos) {
        text.insert(pos, u'‖');
        return text;
    }
    anchor = qBound(0, anchor, static_cast<int>(text.size()));
    if (anchor < pos) {
        text.insert(pos, u'》');
        text.insert(pos, u'‖');
        text.insert(anchor, u'《');
    } else {
        text.insert(anchor, u'《');
        text.insert(pos, u'‖');
    }
    return text;
}
static QString richPreviewPlainText(const MarkdownPreview *preview)
{
    QString out;
    const auto &blks = preview->blocks();
    for (size_t i = 0; i < blks.size(); ++i) {
        if (i > 0)
            out.append(QChar('\n'));
        out.append(blks[i].displayText);
    }
    return out;
}

static int richCursorToFlatPos(const MarkdownPreview *preview, const RichCursorPos &pos)
{
    if (!pos.isValid())
        return 0;
    const auto &blks = preview->blocks();
    int acc = 0;
    const int bi = qBound(0, pos.blockIndex, static_cast<int>(blks.size()) - 1);
    for (int i = 0; i < bi; ++i)
        acc += static_cast<int>(blks[static_cast<size_t>(i)].displayText.size()) + 1;
    acc += qBound(0, pos.charIndex, static_cast<int>(blks[static_cast<size_t>(bi)].displayText.size()));
    return acc;
}

static RichCursorPos flatPosToRichCursor(const MarkdownPreview *preview, int flatPos)
{
    const auto &blks = preview->blocks();
    if (blks.empty())
        return {};
    int rem = qMax(0, flatPos);
    for (int i = 0; i < static_cast<int>(blks.size()); ++i) {
        const int len = static_cast<int>(blks[static_cast<size_t>(i)].displayText.size());
        if (rem <= len || i + 1 == static_cast<int>(blks.size()))
            return {i, -1, qBound(0, rem, len)};
        rem -= (len + 1);
    }
    return {0, -1, 0};
}
}

void MainWindow::onAction_TestCursorSync()
{
    static int s_qaSyncNum = 0;
    TextEdit *editor = addEditorTab(QStringLiteral("QA-Sync-%1").arg(++s_qaSyncNum));
    if (!editor) return;
    editor->setMarkdownHighlight(true);
    MarkdownPreview *preview = currentRichPreview();
    if (!preview) return;

    int total_tested = 0;
    int total_failed = 0;
    do_output(QStringLiteral("\nTest cursor synchronization (RichTextEdit)...\n\n"));

    for (const auto &tc : g_syncTestCase) {
        do_output(tc.m_name + QStringLiteral(": "));
        int pos = 0, anchor = -1;
        const QString initialPlain = syncRemoveCursor(tc.m_initialText, pos, anchor);
        editor->setPlainText(initialPlain);
        preview->setMarkdown(editor->document());
        TextCursor cur(editor->document());
        if (anchor >= 0) {
            cur.setPosition(anchor);
            cur.setPosition(pos, TextCursor::KeepAnchor);
        } else {
            cur.setPosition(pos);
        }
        editor->setTextCursor(cur);
        preview->setCursorFromSrcPos(pos, anchor);
        QCoreApplication::processEvents();

        int pos2 = 0, anchor2 = -1;
        QString exp = tc.m_previewText;
        syncRemoveCursor(exp, pos2, anchor2);
        exp.replace(u'\n', QStringLiteral("\\n"));

        const int prvPos = richCursorToFlatPos(preview, preview->richCursor());
        const bool prvHasSel = preview->hasSelection();
        const int prvAnc = prvHasSel ? richCursorToFlatPos(preview, preview->richAnchor()) : -1;
        QString after = syncFormatWithCursor(
            richPreviewPlainText(preview),
            prvPos,
            prvAnc,
            true);
        after.replace(u'\n', QStringLiteral("\\n"));

        ++total_tested;
        do_output(QStringLiteral("."));
        if (after != exp) {
            ++total_failed;
            do_output(QStringLiteral("\n[FAILED #%1] wrong document text.\n").arg(total_failed));
            do_output(QStringLiteral("Expected: '%1'\n").arg(exp));
            do_output(QStringLiteral("Actual:   '%1'\n").arg(after));
            continue;
        }
        if (pos2 != prvPos) {
            ++total_failed;
            do_output(QStringLiteral("\n[FAILED #%1] wrong cursor position.\n").arg(total_failed));
            do_output(QStringLiteral("Expected: '%1'\n").arg(exp));
            do_output(QStringLiteral("Actual:   '%1'\n").arg(after));
            continue;
        }
        if ((anchor2 >= 0) != prvHasSel || (anchor2 >= 0 && anchor2 != prvAnc)) {
            ++total_failed;
            do_output(QStringLiteral("\n[FAILED #%1] wrong selection anchor.\n").arg(total_failed));
            do_output(QStringLiteral("Expected: '%1'\n").arg(exp));
            do_output(QStringLiteral("Actual:   '%1'\n").arg(after));
            continue;
        }

        //	PtoE チェック（m_editorText が空ならスキップ）
        if (!tc.m_editorText.isEmpty()) {
            QString expE = tc.m_editorText;
            int pos3 = 0, anchor3 = -1;
            syncRemoveCursor(expE, pos3, anchor3);
            expE.replace(u'\n', QStringLiteral("\\n"));

            const RichCursorPos rcPos = flatPosToRichCursor(preview, pos2);
            if (anchor2 >= 0) {
                const RichCursorPos rcAnc = flatPosToRichCursor(preview, anchor2);
                preview->setRichSelection(rcAnc, rcPos, false);
            } else {
                preview->setRichCursor(rcPos, false, false);
            }
            const int srcPos = preview->currentSrcPos();
            const int srcAnchor = preview->hasSelection() ? preview->currentSrcAnchor() : -1;
            editor->setCursorPosition(srcPos, srcAnchor);
            QCoreApplication::processEvents();

            const TextCursor cursorE = editor->textCursor();
            QString afterE = syncFormatWithCursor(
                editor->toPlainText(),
                static_cast<int>(cursorE.position()),
                cursorE.hasSelection() ? static_cast<int>(cursorE.anchor()) : -1,
                false);
            afterE.replace(u'\n', QStringLiteral("\\n"));

            ++total_tested;
            do_output(QStringLiteral("."));
            if (afterE != expE) {
                ++total_failed;
                do_output(QStringLiteral("\n[FAILED #%1] wrong editor text (PtoE).\n").arg(total_failed));
                do_output(QStringLiteral("Expected: '%1'\n").arg(expE));
                do_output(QStringLiteral("Actual:   '%1'\n").arg(afterE));
                continue;
            }
            if (pos3 != static_cast<int>(cursorE.position())) {
                ++total_failed;
                do_output(QStringLiteral("\n[FAILED #%1] wrong editor cursor position (PtoE).\n").arg(total_failed));
                do_output(QStringLiteral("Expected: '%1'\n").arg(expE));
                do_output(QStringLiteral("Actual:   '%1'\n").arg(afterE));
                continue;
            }
            if ((anchor3 >= 0) != cursorE.hasSelection() || (anchor3 >= 0 && anchor3 != static_cast<int>(cursorE.anchor()))) {
                ++total_failed;
                do_output(QStringLiteral("\n[FAILED #%1] wrong editor selection anchor (PtoE).\n").arg(total_failed));
                do_output(QStringLiteral("Expected: '%1'\n").arg(expE));
                do_output(QStringLiteral("Actual:   '%1'\n").arg(afterE));
                continue;
            }
        }
        do_output(QStringLiteral("\n"));
    }

    editor->document()->setModified(false);
    if (m_tabWidget) {
        QWidget *syncTab = m_tabWidget->currentWidget();
        updateTabTitle(syncTab);
        if (total_failed == 0 && syncTab) {
            const int tabIdx = m_tabWidget->indexOf(syncTab);
            if (tabIdx >= 0)
                closeTabForce(tabIdx);
        }
    }

    const double successRate = total_tested > 0 ? (100.0 - total_failed * 100.0 / total_tested) : 0.0;
    const QString mess = QStringLiteral("\nTotal: %1 failed / %2 tested. (Success:%3%)\n")
                             .arg(total_failed).arg(total_tested).arg(successRate, 0, 'f', 1);
    statusBar()->showMessage(mess.trimmed());
    do_output(mess);
}
