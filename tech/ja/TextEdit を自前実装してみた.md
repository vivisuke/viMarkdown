# viMarkdown エディタのために:br:TextEdit を自前実装してみた
::subtitle -- visual Markdown Editor --
::author vivisuke@[Visual Software Laboratory], Neon@[Google Gemini4]

<!--
## 目次
::toc depth=3
-->
## 1. はじめに
筆者が開発している **viMarkdown** は、テキスト編集とレンダリング結果の確認を同時に行う「エディタ＋プレビュー」方式の Markdown エディタである。従来のバージョン(v0.3以下)では、エディタ部の実装に Qt 標準の `QPlainTextEdit` の派生クラスを用いてきた。
しかし、`QPlainTextEdit` には行間を自由に空けられないという制約があるうえ、実テキストには存在しない「ダミー行」を挿入する用途も想定されていない。とりわけダミー行の挿入は、比較対象との行位置を揃える diff 表示に不可欠な機能である。これを `QPlainTextEdit` 上で無理やり実現しようとした結果、超絶技巧的な実装を強いられ、数々のバグに悩まされることとなった。
そこで、v0.4 においてエディタ部である `TextEdit` を一から自前実装したところ、これらの課題を一気に解決することができた。本稿では、自前実装した `TextEdit` のデータ構造およびアルゴリズムについて解説するとともに、パフォーマンス計測結果についても言及する。

**viMarkdown**, a Markdown editor developed by the author, adopts an "editor + preview" architecture that allows editing text while simultaneously viewing the rendered output. In previous versions (v0.3 and earlier), the editor component was implemented as a subclass of Qt's standard `QPlainTextEdit`.

However, `QPlainTextEdit` has limitations: it does not allow arbitrary line spacing, nor is it designed to support inserting "dummy lines" that do not exist in the actual text. In particular, inserting dummy lines is essential for diff views to keep line positions aligned with the compared document. Attempting to force this behavior onto `QPlainTextEdit` required intricate, hacky workarounds and resulted in numerous bugs.

Therefore, in v0.4, the editor component `TextEdit` was implemented from scratch, which resolved all of these issues at once. This article explains the data structures and algorithms behind the custom `TextEdit` implementation and also presents its performance benchmark results.
## 1. QPlainTextEdit 派生クラスの限界
viMarkdown のエディタ部では、文章の視認性を高めるための自由な**行間制御**と、左右ペインの行位置を合わせて差分を比較する **diff 表示のためのダミー行挿入** を実現したかった。
しかし、`QPlainTextEdit` およびその内部モデルである `QTextDocument` は、プレーンテキストの高速な編集に特化した構造となっている反面、レイアウトの柔軟性には大きな制約がある。標準の枠組みでは行間を自由に調整することが難しく、さらに文書データ自体には存在しない仮想的なダミー行を表示上だけ差し込む仕組みも想定されていない。
こうした仕様上の制約を突破するため、描画やレイアウト計算の裏をかくような超絶技巧的実装を積み重ねることになった。しかし、本来の設計意図から外れた強引な拡張であるがゆえに、スクロール位置のズレやカーソル移動、折り返し・選択範囲の描画といった箇所で整合性が崩れやすく、1 つの不具合を直すと別のバグが顔を出すという悪循環に陥った。
結果として、これ以上 `QPlainTextEdit` の派生クラスに手を加え続けるのは保守性の面で限界があると判断し、`QPlainTextEdit` に置き換わる **`TextEdit` クラスを自前で実装する** という決断に至った。次章からは、その設計と実装の詳細について解説する。
## 1. TextEdit アーキテクチャ
### 1. 全体構成（クラス設計と責務分担）
- TextEdit（UI・描画・入力）と TextDocument（文書モデル）を分離し、Qt の QPlainTextEdit / QTextDocument 構成を自前で再設計
- 下位レイヤは gap_buffer<QChar> ← LineMgr（論理行）← ViewLineMgr（折り返し・折り畳み表示行）の階層構造で構成
- TextDocument が ViewLineMgr と UndoMgr を所有し、TextCursor（位置・選択）や MarkdownPreview（プレビュー同期）と連携する責務分担
- TextEdit を中心とした各マネージャの全体図
### 1. バッファデータ構造とgap_buffer
- テキストエディタにおいて、テキストデータを保持・管理する部分を「バッファ」と呼ぶ
  - １次元テキストデータ、インデックス（0 ～ size()-1）で文字位置を指定
  - 指定位置への文字列挿入・削除が可能
- テキストエディタのバッファ構造の選択肢（配列・ギャップバッファ・ピーステーブル・ロープ）と gap_buffer 採用理由
  - 連続メモリによるキャッシュ局所性の高さと、カーソル近傍での挿入・削除が O(1) で動作する特性
  - 実装・デバッグがシンプルで、テキスト本体だけでなく行インデックス等にも汎用的に流用可能
- gap_buffer の実装とアルゴリズム
  - 配列の途中に「ギャップ（空き領域）」を保持するテンプレートコンテナ（m_gapIndex / m_gapSize / m_size）
  - 編集位置へギャップを移動（move_gap）してから挿入・削除を行い、容量不足時はバッファを拡張（Windows では VirtualAlloc で確保）
  - テキスト本体（gap_buffer<QChar>）だけでなく、論理行開始位置や表示行開始番号の管理にも同じ gap_buffer を採用
### 1. TextEdit
- QAbstractScrollArea を継承した自前テキストエディタウィジェット（QPlainTextEdit の代替）
- TextDocument と TextCursor を保持し、画面に見えている可視行だけをオンデマンドで描画・Markdown シンタックスハイライト
- 行間（`m_lineSpacing`）の自由なピクセル指定、行番号エリア（未編集／未保存／保存済みの行強調、折り畳み `▼`/`▶`）を直接制御
- Diff 表示時は文書本体にダミー行を挿入せず、`DiffDisplayRow` の仮想表示行マップで左右ペインの行合わせを実現
- 日本語 IME（プリエディット・候補ウィンドウ追従）、vi キーバインド（`ViEngine`）、矩形（BOX）選択・D&D、罫線編集、入力補完ポップアップまで一貫して統合
### 1. TextDocument
- `QTextDocument` に対応するプレーンテキスト文書モデル（`ViewLineMgr` と `UndoMgr` を所有）
- 編集 API を Undo 記録対象の `insert` / `erase` と、記録しない `insertRaw` / `eraseRaw` に分離（Undo/Redo 実行時の再記録・無限ループを防止）
- 登録された全 `TextCursor` に対して挿入・削除位置を通知し、カーソル・選択範囲や vi マーク位置を自動追従させる
### 1. UndoMgr
- 編集アクション（`ACT_INSERT` / `ACT_DELETE` / `ACT_REPLACE`）と削除・置換文字列を専用バッファに記録して Undo/Redo を管理
- Undo ブロック（`openBlock` / `closeBlock`）により、vi コマンド・一括置換・矩形編集・罫線描画などの複合操作を 1 回の Undo 単位に集約
- 連続する単文字入力のマージと、`prohibitMergeUndo()` による明示的な区切り制御
- 行ごとの編集状態（未編集／未保存／保存済み `LineState`）も履歴に保持し、Undo/Redo 時に行番号エリアの強調表示まで正確に復元
### 1. LineMgr（論理行の管理）
- テキスト本体（`gap_buffer<QChar>`）と論理行情報配列（`gap_buffer<LineInfo>`：行開始位置・Markdown 行種別 `LineType`・編集状態 `LineState`）を一元管理
- 編集を必ず `LineMgr::insert` / `erase` 経由に統一し、テキスト本体と改行インデックスの同期を保証
- **遅延オフセット方式**：ギャップより後ろの行開始位置は書き換えず `m_offset` の加減算だけで $O(1)$ 更新し、ギャップ移動時に通過した行のみオフセットを実体化
- 行開始位置の取得（`lineStartPos`）や文字位置からの行番号検索（`lineAtPos` の二分探索）を高速に実行
### 1. ViewLineMgr（表示行・ダミー行の管理）
- `LineMgr` を継承し、ウィンドウ幅に応じたソフト改行（折り返し）後の表示行を管理
- 半角=1・全角=2・タブストップを考慮した文字幅計算と、編集時に影響を受けた論理行のみを再ラップ（`rewrapLine`）する局所更新
- 論理行ごとの表示行開始番号（`m_vStart`）にも `LineMgr` と同じ `gap_buffer`＋遅延オフセット方式を採用し、長文でも高速に追従
- 見出し・リスト・コードブロック等の折り畳み（`folded` / `hidden`）状態を表示行マップに統合管理
- Diff 表示のダミー行・パディング行は、実テキストを汚染せず `TextEdit` 側の仮想表示行マップ（`DiffDisplayRow`）で表示行と切り離して管理することで、行合わせと行間制御を両立
### 1. TextCursor
- `QTextCursor` 互換のインタフェース（`position` / `anchor` / `MoveMode` / `MoveOperation` / `selectedText` 等）を備え、既存コードや `ViEngine` からの移行コストを低減
- `TextDocument` へ自動登録され、他の編集操作による挿入・削除に応じて位置とアンカーを自動調整
- 表示幅（半角単位）での目標カラム保持（上下移動時の列記憶）と、日本語文字種（ひらがな・カタカナ・漢字・英数・記号）を考慮した単語移動
- 通常の範囲選択に加え、矩形（BOX）選択および改行位置・EOF を超える仮想ボックス選択（`m_hasVirtualBox`）に対応
### 1. MarkdownPreview
- `QTextEdit` をベースに、`TextDocument` を直接参照して自前パーサで `QTextDocument` を直接構築（HTML 中間生成なし）
- **インクリメンタル更新（`updateMarkdown`）**：単一行編集・行分割・行連結・チェックボックス切替時は該当ブロックのみ局所更新し、大規模文書は非同期チャンク構築で応答性を維持
- **双方向カーソル同期（`SyncSpan`）**：ソース文字位置 ⇔ プレビュー文字位置と装飾ネスト深さを 1 対 1 で記録し、プレビュー上からのクリック移動・範囲選択・直接編集を実現
- `ViewLineMgr` の論理行・折り返し比率とブロック対応表による高精度な双方向スクロール同期、およびページレイアウトモード・印刷／PDF 出力のレイアウト統一
## 1. TextEdit パフォーマンス計測結果
- 計測環境・計測条件
- QPlainTextEdit との比較（ピーステーブルも？）
- 文書先頭での文字挿入・削除
- 文書末尾での文字挿入・削除
- 全置換
- 多数編集後のランダムアクセス
## 1. まとめ
- 自前実装して得られた成果と振り返り
- 今後の展望
