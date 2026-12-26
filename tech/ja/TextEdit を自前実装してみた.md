::pagelayout=ON
::columns=2
# viMarkdown エディタのために:br:TextEdit を自前実装してみた
<!-- ::subtitle -- visual Markdown Editor -- -->
::author vivisuke@[Visual Software Laboratory], Neon@[Google Gemini4]

## 目次
::toc depth=3

## 1. はじめに
　筆者が開発している **viMarkdown** は、テキスト編集とレンダリング結果の確認を左右に並べたペインで同時に行う「エディタ＋プレビュー」方式の Markdown エディタである。従来のバージョン(v0.3以下)では、エディタ部の実装に Qt 標準の `QPlainTextEdit` の派生クラスを用いてきた。
　しかし、`QPlainTextEdit` には行間を自由に空けられないという制約があるうえ、実テキストには存在しない「ダミー行」を挿入する用途も想定されていない。とりわけダミー行の挿入は、比較対象との行位置を揃える diff 表示に不可欠な機能である。v0.3 ではこれを `QPlainTextEdit` 上で無理やり実現しようとした結果、超絶技巧的な実装を強いられ、数々のバグに悩まされることとなった。
　そこで、v0.4 においてエディタ部である `TextEdit` を一から自前実装したところ、これらの課題を一気に解決することができた。本稿では、自前実装した `TextEdit` のデータ構造およびアルゴリズムについて解説するとともに、パフォーマンス計測結果についても言及する。
https://github.com/vivisuke/viMarkdown
[https://github.com/vivisuke/viMarkdown](https://github.com/vivisuke/viMarkdown)


## 1. QPlainTextEdit 派生クラスの限界
　viMarkdown のエディタ部では、文章の視認性を高めるための自由な**行間制御**と、左右ペインの行位置を合わせて差分を比較する **diff 表示のためのダミー行挿入** を実現したかった。
　しかし、`QPlainTextEdit` およびその内部モデルである `QTextDocument` は、プレーンテキストの高速な編集に特化した構造となっている反面、レイアウトの柔軟性には大きな制約がある。標準の枠組みでは行間を自由に調整することが難しく、さらに文書データ自体には存在しない仮想的なダミー行を表示上だけ差し込む仕組みも想定されていない。
　こうした仕様上の制約を突破するため、描画やレイアウト計算の裏をかくような超絶技巧的実装を積み重ねることになった。しかし、本来の設計意図から外れた強引な拡張であるがゆえに、スクロール位置のズレやカーソル移動、折り返し・選択範囲の描画といった箇所で整合性が崩れやすく、1 つの不具合を直すと別のバグが顔を出すという悪循環に陥った。
　結果として、これ以上 `QPlainTextEdit` の派生クラスに手を加え続けるのは保守性の面で限界があると判断し、`QPlainTextEdit` に置き換わる **`TextEdit` クラスを自前で実装する** という決断に至った。次章からは、その設計と実装の詳細について解説する。
## 1. TextEdit アーキテクチャ
### 1. 全体構成（クラス設計と責務分担）
　本エディタでは、UI・描画・入力を担う `TextEdit` と、文書データを管理する `TextDocument` を明確に分離し、Qt 標準の `QPlainTextEdit` / `QTextDocument` に相当する構成を自前で再設計した。
　`TextDocument` は表示行を扱う `ViewLineMgr` と編集履歴を管理する `UndoMgr` を所有する。下位レイヤは、文字バッファである `gap_buffer<QChar>` を最下層とし、その上に論理行を管理する `LineMgr`、さらに折り返しや折り畳みを反映した表示行を管理する `ViewLineMgr` を重ねる階層構造で構成した。
　また、位置・選択範囲を扱う `TextCursor` やプレビュー同期を担う `MarkdownPreview` が `TextEdit`・`TextDocument` と連携することで、各コンポーネントの責務を明確に分担している。`TextEdit` を中心とした各マネージャの全体構成を下図に示す。
```SVG
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 460" width="640" height="460">
  <!-- 背景 -->
  <rect x="0" y="0" width="640" height="460" fill="#ffffff"/>

  <!-- 層グループ枠：UI・プレビュー層 -->
  <rect x="16" y="14" width="608" height="96" rx="6" fill="#f8fafc" stroke="#cbd5e1" stroke-width="1.2" stroke-dasharray="4,3"/>
  <text x="26" y="30" font-family="sans-serif" font-size="10.5" fill="#64748b">UI・プレビュー層</text>

  <!-- 層グループ枠：文書モデル・データ構造層 -->
  <rect x="16" y="126" width="608" height="320" rx="6" fill="#ffffff" stroke="#cbd5e1" stroke-width="1.2" stroke-dasharray="4,3"/>
  <text x="26" y="142" font-family="sans-serif" font-size="10.5" fill="#64748b">文書モデル・データ構造層</text>

  <!-- 下位レイヤ枠 -->
  <rect x="36" y="242" width="352" height="190" rx="6" fill="#f8fafc" stroke="#94a3b8" stroke-width="1.2" stroke-dasharray="3,2"/>
  <text x="46" y="258" font-family="sans-serif" font-size="10.5" fill="#475569">行・バッファ階層（下位レイヤ）</text>

  <!-- ================= 接続線・矢印 ================= -->

  <!-- TextCursor <-> TextEdit -->
  <line x1="170" y1="69" x2="208" y2="69" stroke="#475569" stroke-width="1.5"/>
  <polygon points="164,69 172,65 172,73" fill="#475569"/>
  <polygon points="214,69 206,65 206,73" fill="#475569"/>

  <!-- TextEdit <-> MarkdownPreview -->
  <line x1="432" y1="69" x2="466" y2="69" stroke="#475569" stroke-width="1.5"/>
  <polygon points="426,69 434,65 434,73" fill="#475569"/>
  <polygon points="472,69 464,65 464,73" fill="#475569"/>
  <text x="449" y="61" text-anchor="middle" font-family="sans-serif" font-size="10" fill="#475569">同期</text>

  <!-- TextEdit -> TextDocument -->
  <line x1="320" y1="100" x2="320" y2="144" stroke="#334155" stroke-width="1.6"/>
  <polygon points="320,150 316,142 324,142" fill="#334155"/>
  <text x="328" y="123" font-family="sans-serif" font-size="10" fill="#475569">操作・描画参照</text>

  <!-- TextCursor -> TextDocument -->
  <polyline points="96,96 96,178 208,178" fill="none" stroke="#64748b" stroke-width="1.4"/>
  <polygon points="214,178 206,174 206,182" fill="#64748b"/>
  <text x="155" y="172" text-anchor="middle" font-family="sans-serif" font-size="10" fill="#475569">位置・選択連携</text>

  <!-- MarkdownPreview -> TextDocument -->
  <polyline points="542,96 542,178 432,178" fill="none" stroke="#64748b" stroke-width="1.4"/>
  <polygon points="426,178 434,174 434,182" fill="#64748b"/>
  <text x="484" y="172" text-anchor="middle" font-family="sans-serif" font-size="10" fill="#475569">変更通知・参照</text>

  <!-- TextDocument ◆-> ViewLineMgr & UndoMgr (所有) -->
  <polygon points="320,206 324,212 320,218 316,212" fill="#0f766e"/>
  <line x1="320" y1="218" x2="320" y2="226" stroke="#0f766e" stroke-width="1.5"/>
  <text x="330" y="220" font-family="sans-serif" font-size="10" fill="#0f766e">所有</text>
  <!-- 左枝 -> ViewLineMgr -->
  <polyline points="320,226 212,226 212,262" fill="none" stroke="#0f766e" stroke-width="1.5"/>
  <polygon points="212,268 208,260 216,260" fill="#0f766e"/>
  <!-- 右枝 -> UndoMgr -->
  <polyline points="320,226 515,226 515,262" fill="none" stroke="#0f766e" stroke-width="1.5"/>
  <polygon points="515,268 511,260 519,260" fill="#0f766e"/>

  <!-- ViewLineMgr -> LineMgr -->
  <line x1="212" y1="310" x2="212" y2="322" stroke="#475569" stroke-width="1.5"/>
  <polygon points="212,328 208,320 216,320" fill="#475569"/>

  <!-- LineMgr -> gap_buffer<QChar> -->
  <line x1="212" y1="368" x2="212" y2="380" stroke="#475569" stroke-width="1.5"/>
  <polygon points="212,386 208,378 216,378" fill="#475569"/>

  <!-- ================= コンポーネント矩形 ================= -->

  <!-- TextCursor -->
  <rect x="28" y="42" width="136" height="54" rx="6" fill="#ffffff" stroke="#64748b" stroke-width="1.5"/>
  <text x="96" y="64" text-anchor="middle" font-family="sans-serif" font-size="13" font-weight="bold" fill="#1e293b">TextCursor</text>
  <text x="96" y="83" text-anchor="middle" font-family="sans-serif" font-size="11" fill="#475569">位置・選択</text>

  <!-- TextEdit (中心コンポーネント) -->
  <rect x="214" y="38" width="212" height="62" rx="6" fill="#eff6ff" stroke="#1d4ed8" stroke-width="2"/>
  <text x="320" y="63" text-anchor="middle" font-family="sans-serif" font-size="15" font-weight="bold" fill="#1e3a8a">TextEdit</text>
  <text x="320" y="84" text-anchor="middle" font-family="sans-serif" font-size="11.5" fill="#1e40af">UI・描画・入力</text>

  <!-- MarkdownPreview -->
  <rect x="472" y="42" width="140" height="54" rx="6" fill="#ffffff" stroke="#64748b" stroke-width="1.5"/>
  <text x="542" y="64" text-anchor="middle" font-family="sans-serif" font-size="12.5" font-weight="bold" fill="#1e293b">MarkdownPreview</text>
  <text x="542" y="83" text-anchor="middle" font-family="sans-serif" font-size="11" fill="#475569">プレビュー同期</text>

  <!-- TextDocument -->
  <rect x="214" y="150" width="212" height="56" rx="6" fill="#f0fdfa" stroke="#0f766e" stroke-width="1.8"/>
  <text x="320" y="174" text-anchor="middle" font-family="sans-serif" font-size="14" font-weight="bold" fill="#134e4a">TextDocument</text>
  <text x="320" y="193" text-anchor="middle" font-family="sans-serif" font-size="11" fill="#115e59">文書モデル</text>

  <!-- ViewLineMgr -->
  <rect x="54" y="268" width="316" height="42" rx="5" fill="#ffffff" stroke="#334155" stroke-width="1.4"/>
  <text x="212" y="285" text-anchor="middle" font-family="sans-serif" font-size="13" font-weight="bold" fill="#0f172a">ViewLineMgr</text>
  <text x="212" y="301" text-anchor="middle" font-family="sans-serif" font-size="10.5" fill="#475569">表示行（折り返し・折り畳み）</text>

  <!-- LineMgr -->
  <rect x="54" y="328" width="316" height="40" rx="5" fill="#ffffff" stroke="#334155" stroke-width="1.4"/>
  <text x="212" y="344" text-anchor="middle" font-family="sans-serif" font-size="13" font-weight="bold" fill="#0f172a">LineMgr</text>
  <text x="212" y="360" text-anchor="middle" font-family="sans-serif" font-size="10.5" fill="#475569">論理行管理</text>

  <!-- gap_buffer<QChar> -->
  <rect x="54" y="386" width="316" height="38" rx="5" fill="#f1f5f9" stroke="#334155" stroke-width="1.4"/>
  <text x="212" y="402" text-anchor="middle" font-family="sans-serif" font-size="13" font-weight="bold" fill="#0f172a">gap_buffer&lt;QChar&gt;</text>
  <text x="212" y="417" text-anchor="middle" font-family="sans-serif" font-size="10.5" fill="#475569">文字バッファ</text>

  <!-- UndoMgr -->
  <rect x="426" y="268" width="178" height="52" rx="5" fill="#ffffff" stroke="#334155" stroke-width="1.4"/>
  <text x="515" y="290" text-anchor="middle" font-family="sans-serif" font-size="13" font-weight="bold" fill="#0f172a">UndoMgr</text>
  <text x="515" y="309" text-anchor="middle" font-family="sans-serif" font-size="10.5" fill="#475569">編集履歴・Undo/Redo</text>

  <!-- ================= 凡例 ================= -->
  <rect x="426" y="352" width="178" height="80" rx="5" fill="#f8fafc" stroke="#cbd5e1" stroke-width="1"/>
  <text x="436" y="367" font-family="sans-serif" font-size="10" font-weight="bold" fill="#475569">凡例</text>

  <!-- 凡例1: 所有 -->
  <polygon points="436,383 440,379 444,383 440,387" fill="#0f766e"/>
  <line x1="444" y1="383" x2="464" y2="383" stroke="#0f766e" stroke-width="1.4"/>
  <polygon points="470,383 462,379 462,387" fill="#0f766e"/>
  <text x="478" y="387" font-family="sans-serif" font-size="10" fill="#334155">所有（コンポジション）</text>

  <!-- 凡例2: 双方向連携 -->
  <line x1="442" y1="402" x2="464" y2="402" stroke="#475569" stroke-width="1.4"/>
  <polygon points="436,402 444,398 444,406" fill="#475569"/>
  <polygon points="470,402 462,398 462,406" fill="#475569"/>
  <text x="478" y="406" font-family="sans-serif" font-size="10" fill="#334155">双方向連携・同期</text>

  <!-- 凡例3: 参照・利用 -->
  <line x1="436" y1="421" x2="464" y2="421" stroke="#475569" stroke-width="1.4"/>
  <polygon points="470,421 462,417 462,425" fill="#475569"/>
  <text x="478" y="425" font-family="sans-serif" font-size="10" fill="#334155">参照・下位レイヤ利用</text>
</svg>
```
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
