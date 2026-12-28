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
<!--[https://github.com/vivisuke/viMarkdown](https://github.com/vivisuke/viMarkdown)-->

## 1. QPlainTextEdit 派生クラスの限界
　viMarkdown のエディタ部では、文章の視認性を高めるための自由な**行間制御**と、左右ペインの行位置を合わせて差分を比較する **diff 表示のためのダミー行挿入** を実現したかった。
　しかし、`QPlainTextEdit` およびその内部モデルである `QTextDocument` は、プレーンテキストの高速な編集に特化した構造となっている反面、レイアウトの柔軟性には大きな制約がある。標準の枠組みでは行間を自由に調整することが難しく、さらに文書データ自体には存在しない仮想的なダミー行を表示上だけ差し込む仕組みも想定されていない。
　こうした仕様上の制約を突破するため、描画やレイアウト計算の裏をかくような超絶技巧的実装を積み重ねることになった。しかし、本来の設計意図から外れた強引な拡張であるがゆえに、スクロール位置のズレやカーソル移動、折り返し・選択範囲の描画といった箇所で整合性が崩れやすく、1 つの不具合を直すと別のバグが顔を出すという悪循環に陥った。
　結果として、これ以上 `QPlainTextEdit` の派生クラスに手を加え続けるのは保守性の面で限界があると判断し、`QPlainTextEdit` に置き換わる **`TextEdit` クラスを自前で実装する** という決断に至った。次章からは、その設計と実装の詳細について解説する。
---
## 1. TextEdit アーキテクチャ
### 1. 全体構成（クラス設計と責務分担）
　本エディタでは、UI・描画・入力を担う `TextEdit` と、文書データを管理する `TextDocument` を明確に分離し、Qt 標準の `QPlainTextEdit` / `QTextDocument` に相当する構成を自前で再設計した。
　`TextDocument` は表示行を扱う `ViewLineMgr` と編集履歴を管理する `UndoMgr` を所有する。下位レイヤは、文字バッファである `gap_buffer<QChar>` を最下層とし、その上に論理行を管理する `LineMgr`、さらに折り返しや折り畳みを反映した表示行を管理する `ViewLineMgr` を重ねる階層構造で構成した。
　また、位置・選択範囲を扱う `TextCursor` やプレビュー同期を担う `MarkdownPreview` が `TextEdit`・`TextDocument` と連携することで、各コンポーネントの責務を明確に分担している。`TextEdit` を中心とした各マネージャの全体構成を図1.に示す。
```SVG
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 460" width="640" height="460">
  <!-- 背景 -->
  <rect x="0" y="0" width="640" height="460" fill="#ffffff"/>

  <!-- 層グループ枠：UI・プレビュー層 -->
  <rect x="16" y="14" width="608" height="96" rx="6" fill="#f8fafc" stroke="#cbd5e1" stroke-width="1.2" stroke-dasharray="4,3"/>
  <text x="26" y="30" font-family="MS Gothic" font-size="10.5" fill="#64748b">UI・プレビュー層</text>

  <!-- 層グループ枠：文書モデル・データ構造層 -->
  <rect x="16" y="126" width="608" height="320" rx="6" fill="#ffffff" stroke="#cbd5e1" stroke-width="1.2" stroke-dasharray="4,3"/>
  <text x="26" y="142" font-family="MS Gothic" font-size="10.5" fill="#64748b">文書モデル・データ構造層</text>

  <!-- 下位レイヤ枠 -->
  <rect x="36" y="242" width="352" height="190" rx="6" fill="#f8fafc" stroke="#94a3b8" stroke-width="1.2" stroke-dasharray="3,2"/>
  <text x="46" y="258" font-family="MS Gothic" font-size="10.5" fill="#475569">行・バッファ階層（下位レイヤ）</text>

  <!-- ================= 接続線・矢印 ================= -->

  <!-- TextCursor <-> TextEdit -->
  <line x1="170" y1="69" x2="208" y2="69" stroke="#475569" stroke-width="1.5"/>
  <polygon points="164,69 172,65 172,73" fill="#475569"/>
  <polygon points="214,69 206,65 206,73" fill="#475569"/>

  <!-- TextEdit <-> MarkdownPreview -->
  <line x1="432" y1="69" x2="466" y2="69" stroke="#475569" stroke-width="1.5"/>
  <polygon points="426,69 434,65 434,73" fill="#475569"/>
  <polygon points="472,69 464,65 464,73" fill="#475569"/>
  <text x="449" y="61" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#475569">同期</text>

  <!-- TextEdit -> TextDocument -->
  <line x1="320" y1="100" x2="320" y2="144" stroke="#334155" stroke-width="1.6"/>
  <polygon points="320,150 316,142 324,142" fill="#334155"/>
  <text x="328" y="123" font-family="MS Gothic" font-size="10" fill="#475569">操作・描画参照</text>

  <!-- TextCursor -> TextDocument -->
  <polyline points="96,96 96,178 208,178" fill="none" stroke="#64748b" stroke-width="1.4"/>
  <polygon points="214,178 206,174 206,182" fill="#64748b"/>
  <text x="155" y="172" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#475569">位置・選択連携</text>

  <!-- MarkdownPreview -> TextDocument -->
  <polyline points="542,96 542,178 432,178" fill="none" stroke="#64748b" stroke-width="1.4"/>
  <polygon points="426,178 434,174 434,182" fill="#64748b"/>
  <text x="484" y="172" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#475569">変更通知・参照</text>

  <!-- TextDocument ◆-> ViewLineMgr & UndoMgr (所有) -->
  <polygon points="320,206 324,212 320,218 316,212" fill="#0f766e"/>
  <line x1="320" y1="218" x2="320" y2="226" stroke="#0f766e" stroke-width="1.5"/>
  <text x="330" y="220" font-family="MS Gothic" font-size="10" fill="#0f766e">所有</text>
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
  <text x="96" y="64" text-anchor="middle" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#1e293b">TextCursor</text>
  <text x="96" y="83" text-anchor="middle" font-family="MS Gothic" font-size="11" fill="#475569">位置・選択</text>

  <!-- TextEdit (中心コンポーネント) -->
  <rect x="214" y="38" width="212" height="62" rx="6" fill="#eff6ff" stroke="#1d4ed8" stroke-width="2"/>
  <text x="320" y="63" text-anchor="middle" font-family="MS Gothic" font-size="15" font-weight="bold" fill="#1e3a8a">TextEdit</text>
  <text x="320" y="84" text-anchor="middle" font-family="MS Gothic" font-size="11.5" fill="#1e40af">UI・描画・入力</text>

  <!-- MarkdownPreview -->
  <rect x="472" y="42" width="140" height="54" rx="6" fill="#ffffff" stroke="#64748b" stroke-width="1.5"/>
  <text x="542" y="64" text-anchor="middle" font-family="MS Gothic" font-size="12.5" font-weight="bold" fill="#1e293b">MarkdownPreview</text>
  <text x="542" y="83" text-anchor="middle" font-family="MS Gothic" font-size="11" fill="#475569">プレビュー同期</text>

  <!-- TextDocument -->
  <rect x="214" y="150" width="212" height="56" rx="6" fill="#f0fdfa" stroke="#0f766e" stroke-width="1.8"/>
  <text x="320" y="174" text-anchor="middle" font-family="MS Gothic" font-size="14" font-weight="bold" fill="#134e4a">TextDocument</text>
  <text x="320" y="193" text-anchor="middle" font-family="MS Gothic" font-size="11" fill="#115e59">文書モデル</text>

  <!-- ViewLineMgr -->
  <rect x="54" y="268" width="316" height="42" rx="5" fill="#ffffff" stroke="#334155" stroke-width="1.4"/>
  <text x="212" y="285" text-anchor="middle" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#0f172a">ViewLineMgr</text>
  <text x="212" y="301" text-anchor="middle" font-family="MS Gothic" font-size="10.5" fill="#475569">表示行（折り返し・折り畳み）</text>

  <!-- LineMgr -->
  <rect x="54" y="328" width="316" height="40" rx="5" fill="#ffffff" stroke="#334155" stroke-width="1.4"/>
  <text x="212" y="344" text-anchor="middle" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#0f172a">LineMgr</text>
  <text x="212" y="360" text-anchor="middle" font-family="MS Gothic" font-size="10.5" fill="#475569">論理行管理</text>

  <!-- gap_buffer<QChar> -->
  <rect x="54" y="386" width="316" height="38" rx="5" fill="#f1f5f9" stroke="#334155" stroke-width="1.4"/>
  <text x="212" y="402" text-anchor="middle" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#0f172a">gap_buffer&lt;QChar&gt;</text>
  <text x="212" y="417" text-anchor="middle" font-family="MS Gothic" font-size="10.5" fill="#475569">文字バッファ</text>

  <!-- UndoMgr -->
  <rect x="426" y="268" width="178" height="52" rx="5" fill="#ffffff" stroke="#334155" stroke-width="1.4"/>
  <text x="515" y="290" text-anchor="middle" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#0f172a">UndoMgr</text>
  <text x="515" y="309" text-anchor="middle" font-family="MS Gothic" font-size="10.5" fill="#475569">編集履歴・Undo/Redo</text>

  <!-- ================= 凡例 ================= -->
  <rect x="426" y="352" width="178" height="80" rx="5" fill="#f8fafc" stroke="#cbd5e1" stroke-width="1"/>
  <text x="436" y="367" font-family="MS Gothic" font-size="10" font-weight="bold" fill="#475569">凡例</text>

  <!-- 凡例1: 所有 -->
  <polygon points="436,383 440,379 444,383 440,387" fill="#0f766e"/>
  <line x1="444" y1="383" x2="464" y2="383" stroke="#0f766e" stroke-width="1.4"/>
  <polygon points="470,383 462,379 462,387" fill="#0f766e"/>
  <text x="478" y="387" font-family="MS Gothic" font-size="10" fill="#334155">所有（コンポジション）</text>

  <!-- 凡例2: 双方向連携 -->
  <line x1="442" y1="402" x2="464" y2="402" stroke="#475569" stroke-width="1.4"/>
  <polygon points="436,402 444,398 444,406" fill="#475569"/>
  <polygon points="470,402 462,398 462,406" fill="#475569"/>
  <text x="478" y="406" font-family="MS Gothic" font-size="10" fill="#334155">双方向連携・同期</text>

  <!-- 凡例3: 参照・利用 -->
  <line x1="436" y1="421" x2="464" y2="421" stroke="#475569" stroke-width="1.4"/>
  <polygon points="470,421 462,417 462,425" fill="#475569"/>
  <text x="478" y="425" font-family="MS Gothic" font-size="10" fill="#334155">参照・下位レイヤ利用</text>
</svg>
```
Figure: 全体校正図
### 1. バッファデータ構造とgap_buffer
　テキストエディタにおいてテキストデータを保持・管理する部分を「バッファ」と呼び、`0` 〜 `size()-1` のインデックスで位置を指定して文字列の挿入・削除を行う 1 次元データとして扱う。データ構造の選択肢には配列、ギャップバッファ、ピーステーブル、ロープがあるが、連続メモリによるキャッシュ局所性の高さ、カーソル近傍での $O(1)$ の挿入・削除性能、さらに実装・デバッグの簡潔さと他用途への流用性を重視し、ギャップバッファ（`gap_buffer`）を採用した。
　`gap_buffer` は配列の途中に空き領域（ギャップ）を保持するテンプレートコンテナであり、`m_gapIndex`・`m_gapSize`・`m_size` で状態を管理する。編集位置へギャップを移動（`move_gap`）してから挿入・削除を行い、容量不足時はバッファを拡張する（Windows では `VirtualAlloc` を使用）。また、テキスト本体（`gap_buffer<QChar>`）だけでなく、論理行開始位置や表示行開始番号の管理にも同じ `gap_buffer` を利用している。
```SVG
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 370" width="640" height="370">
  <!-- 背景 -->
  <rect x="0" y="0" width="640" height="370" fill="#ffffff"/>

  <!-- 1. 内部メモリ構造 -->
  <rect x="12" y="10" width="616" height="148" rx="6" fill="#f8fafc" stroke="#cbd5e1" stroke-width="1.2"/>
  <text x="24" y="31" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#1e293b">1. gap_buffer の連続メモリ構造（例: "HelloWorld"）</text>

  <!-- 論理インデックス（左側） -->
  <text x="68"  y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">0</text>
  <text x="110" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">1</text>
  <text x="152" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">2</text>
  <text x="194" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">3</text>
  <text x="236" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">4</text>

  <!-- m_gapSize ブラケット -->
  <text x="320" y="48" text-anchor="middle" font-family="monospace" font-size="11.5" font-weight="bold" fill="#b45309">m_gapSize = 3</text>
  <path d="M259,58 L259,53 L381,53 L381,58" fill="none" stroke="#d97706" stroke-width="1.3"/>

  <!-- 論理インデックス（右側） -->
  <text x="404" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">5</text>
  <text x="446" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">6</text>
  <text x="488" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">7</text>
  <text x="530" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">8</text>
  <text x="572" y="56" text-anchor="middle" font-family="monospace" font-size="11" fill="#64748b">9</text>

  <!-- 前半データセル (0..4) -->
  <rect x="47"  y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="89"  y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="131" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="173" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="215" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <text x="68"  y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">H</text>
  <text x="110" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">e</text>
  <text x="152" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">l</text>
  <text x="194" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">l</text>
  <text x="236" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">o</text>

  <!-- ギャップ領域 -->
  <rect x="257" y="62" width="126" height="36" fill="#fef3c7" stroke="#d97706" stroke-width="1.5" stroke-dasharray="4,3"/>
  <line x1="299" y1="62" x2="299" y2="98" stroke="#fcd34d" stroke-width="1" stroke-dasharray="3,3"/>
  <line x1="341" y1="62" x2="341" y2="98" stroke="#fcd34d" stroke-width="1" stroke-dasharray="3,3"/>
  <text x="320" y="85" text-anchor="middle" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#b45309">GAP（空き領域）</text>

  <!-- 後半データセル (5..9) -->
  <rect x="383" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="425" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="467" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="509" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <rect x="551" y="62" width="42" height="36" fill="#dbeafe" stroke="#2563eb" stroke-width="1.2"/>
  <text x="404" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">W</text>
  <text x="446" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">o</text>
  <text x="488" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">r</text>
  <text x="530" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">l</text>
  <text x="572" y="85" text-anchor="middle" font-family="monospace" font-size="15" font-weight="bold" fill="#1e3a8a">d</text>

  <!-- m_gapIndex ポインタ -->
  <polygon points="257,101 252,110 262,110" fill="#b45309"/>
  <line x1="257" y1="110" x2="257" y2="119" stroke="#b45309" stroke-width="1.5"/>
  <text x="257" y="132" text-anchor="middle" font-family="monospace" font-size="11.5" font-weight="bold" fill="#b45309">m_gapIndex = 5</text>

  <!-- m_size 補足 -->
  <text x="320" y="149" text-anchor="middle" font-family="MS Gothic" font-size="11.5" fill="#475569">論理サイズ m_size = 10（0 〜 size()-1 の1次元配列としてアクセス／連続メモリで高キャッシュ局所性）</text>

  <!-- 2. 挿入・削除 O(1) -->
  <rect x="12" y="168" width="302" height="106" rx="6" fill="#f0fdf4" stroke="#86efac" stroke-width="1.2"/>
  <text x="24" y="188" font-family="MS Gothic" font-size="12.5" font-weight="bold" fill="#166534">2. ギャップ位置での挿入・削除：O(1)</text>

  <rect x="30"  y="198" width="34" height="28" fill="#dbeafe" stroke="#2563eb" stroke-width="1.1"/>
  <text x="47"  y="217" text-anchor="middle" font-family="monospace" font-size="13" font-weight="bold" fill="#1e3a8a">o</text>
  <rect x="64"  y="198" width="34" height="28" fill="#bbf7d0" stroke="#16a34a" stroke-width="1.6"/>
  <text x="81"  y="217" text-anchor="middle" font-family="monospace" font-size="14" font-weight="bold" fill="#14532d">!</text>
  <rect x="98"  y="198" width="68" height="28" fill="#fef3c7" stroke="#d97706" stroke-width="1.3" stroke-dasharray="3,2"/>
  <text x="132" y="216" text-anchor="middle" font-family="MS Gothic" font-size="11" font-weight="bold" fill="#b45309">GAP (2)</text>
  <rect x="166" y="198" width="34" height="28" fill="#dbeafe" stroke="#2563eb" stroke-width="1.1"/>
  <text x="183" y="217" text-anchor="middle" font-family="monospace" font-size="13" font-weight="bold" fill="#1e3a8a">W</text>
  <text x="210" y="216" font-family="monospace" font-size="11" fill="#166534">insert('!')</text>

  <text x="24" y="245" font-family="MS Gothic" font-size="11" fill="#334155">・要素移動なしで m_gapIndex++ / m_gapSize--</text>
  <text x="24" y="263" font-family="MS Gothic" font-size="11" fill="#334155">・容量不足時のみ拡張（Windows: VirtualAlloc）</text>

  <!-- 3. move_gap -->
  <rect x="326" y="168" width="302" height="106" rx="6" fill="#eff6ff" stroke="#93c5fd" stroke-width="1.2"/>
  <text x="338" y="188" font-family="MS Gothic" font-size="12.5" font-weight="bold" fill="#1e40af">3. ギャップ移動：move_gap(pos)</text>

  <rect x="342" y="198" width="32" height="28" fill="#dbeafe" stroke="#2563eb" stroke-width="1.1"/>
  <text x="358" y="217" text-anchor="middle" font-family="monospace" font-size="13" font-weight="bold" fill="#1e3a8a">e</text>
  <rect x="374" y="198" width="68" height="28" fill="#fef3c7" stroke="#d97706" stroke-width="1.3" stroke-dasharray="3,2"/>
  <text x="408" y="216" text-anchor="middle" font-family="MS Gothic" font-size="11" font-weight="bold" fill="#b45309">新 GAP</text>
  <rect x="442" y="198" width="32" height="28" fill="#e0e7ff" stroke="#4f46e5" stroke-width="1.2"/>
  <text x="458" y="217" text-anchor="middle" font-family="monospace" font-size="13" font-weight="bold" fill="#312e81">l</text>
  <rect x="474" y="198" width="32" height="28" fill="#e0e7ff" stroke="#4f46e5" stroke-width="1.2"/>
  <text x="490" y="217" text-anchor="middle" font-family="monospace" font-size="13" font-weight="bold" fill="#312e81">o</text>
  <rect x="506" y="198" width="32" height="28" fill="#dbeafe" stroke="#2563eb" stroke-width="1.1"/>
  <text x="522" y="217" text-anchor="middle" font-family="monospace" font-size="13" font-weight="bold" fill="#1e3a8a">W</text>
  <!-- 移動矢印 -->
  <path d="M400,196 Q442,185 480,196" fill="none" stroke="#4f46e5" stroke-width="1.4"/>
  <polygon points="484,197 476,192 478,199" fill="#4f46e5"/>
  <text x="546" y="216" font-family="MS Gothic" font-size="10.5" fill="#3730a3">差分移動</text>

  <text x="338" y="245" font-family="MS Gothic" font-size="11" fill="#334155">・編集位置へギャップを移動してから挿入・削除</text>
  <text x="338" y="263" font-family="MS Gothic" font-size="11" fill="#334155">・カーソル近傍での連続編集は移動が少なく高速</text>

  <!-- 4. テンプレート共通利用 -->
  <rect x="12" y="284" width="616" height="74" rx="6" fill="#f8fafc" stroke="#cbd5e1" stroke-width="1.2"/>
  <text x="24" y="304" font-family="MS Gothic" font-size="12.5" font-weight="bold" fill="#1e293b">4. テンプレートコンテナ gap_buffer&lt;T&gt; の共通利用</text>

  <rect x="24" y="313" width="188" height="36" rx="5" fill="#ffffff" stroke="#3b82f6" stroke-width="1.2"/>
  <text x="118" y="328" text-anchor="middle" font-family="monospace" font-size="11.5" font-weight="bold" fill="#1d4ed8">gap_buffer&lt;QChar&gt;</text>
  <text x="118" y="343" text-anchor="middle" font-family="MS Gothic" font-size="11" fill="#475569">テキスト本体の保持</text>

  <rect x="226" y="313" width="188" height="36" rx="5" fill="#ffffff" stroke="#10b981" stroke-width="1.2"/>
  <text x="320" y="328" text-anchor="middle" font-family="monospace" font-size="11.5" font-weight="bold" fill="#047857">gap_buffer&lt;LineInfo&gt;</text>
  <text x="320" y="343" text-anchor="middle" font-family="MS Gothic" font-size="11" fill="#475569">論理行の開始位置管理</text>

  <rect x="428" y="313" width="188" height="36" rx="5" fill="#ffffff" stroke="#8b5cf6" stroke-width="1.2"/>
  <text x="522" y="328" text-anchor="middle" font-family="monospace" font-size="11.5" font-weight="bold" fill="#6d28d9">gap_buffer&lt;pos_t&gt;</text>
  <text x="522" y="343" text-anchor="middle" font-family="MS Gothic" font-size="11" fill="#475569">表示行の開始番号管理</text>
</svg>
```
Figure: gep_vector
### 1. TextEdit
　`TextEdit` は、`QPlainTextEdit` の代替として `QAbstractScrollArea` を継承して実装した自前のテキストエディタウィジェットである。`TextDocument` と `TextCursor` を保持し、画面に見えている可視行のみをオンデマンドで描画および Markdown シンタックスハイライトする。また、行間（`m_lineSpacing`）の自由なピクセル指定や、行番号エリアにおける編集状態（未編集・未保存・保存済み）の行強調、折り畳み記号（`▼`/`▶`）の表示も直接制御している。
　Diff 表示時には、文書本体へダミー行を挿入せず、`DiffDisplayRow` による仮想表示行マップを介して左右ペインの行合わせを実現した。これにより、文書データに影響を与えることなく差分比較表示が可能となっている。
　さらに、日本語 IME（プリエディット描画および変換候補ウィンドウの追従）、`ViEngine` による vi キーバインド、矩形（BOX）選択やドラッグ＆ドロップ（D&D）、罫線編集、入力補完ポップアップといった高度な編集機能まで一貫して統合している。
### 1. TextDocument
　`TextDocument` は、Qt の `QTextDocument` に対応するプレーンテキスト文書モデルであり、`ViewLineMgr` と `UndoMgr` を所有する。
　編集 API は、Undo 履歴への記録対象となる `insert` / `erase` と、記録を行わない `insertRaw` / `eraseRaw` の 2 系統に明確に分離した。これにより、Undo/Redo の実行時に編集操作が再度履歴に積まれてしまう問題や無限ループを防いでいる。
　また、登録されているすべての `TextCursor` に対して挿入・削除位置を通知する仕組みを備えており、テキストの変更に応じてカーソル位置・選択範囲や vi マーク位置を自動的に追従させている。
### 1. UndoMgr
　`UndoMgr` は、編集アクション（`ACT_INSERT` / `ACT_DELETE` / `ACT_REPLACE`）と削除・置換された文字列を専用バッファに記録することで Undo/Redo を管理する。vi コマンド、一括置換、矩形編集、罫線描画といった複数回の編集を伴う複合操作については、`openBlock` / `closeBlock` による Undo ブロックを用いて 1 回の Undo 単位に集約している。
　また、連続する単文字入力を自動でマージする一方、`prohibitMergeUndo()` によって明示的に履歴の区切りを制御できる。さらに、行ごとの編集状態（未編集・未保存・保存済みを表す `LineState`）も履歴に保持しており、Undo/Redo の実行時にも行番号エリアの強調表示まで正確に復元する。

```SVG
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 660 476" width="660" height="476">
  <!-- 背景 -->
  <rect x="0" y="0" width="660" height="476" fill="#ffffff"/>

  <!-- タイトル -->
  <text x="330" y="24" text-anchor="middle" font-family="MS Gothic" font-size="14" font-weight="bold" fill="#0f172a">UndoMgr の内部構造と履歴管理の仕組み</text>

  <!-- ================= 上段：編集操作の入力・集約 ================= -->

  <!-- 左：単文字の連続入力 -->
  <rect x="20" y="40" width="292" height="84" rx="6" fill="#f8fafc" stroke="#64748b" stroke-width="1.4"/>
  <text x="166" y="61" text-anchor="middle" font-family="MS Gothic" font-size="12" font-weight="bold" fill="#1e293b">単文字の連続入力</text>
  <text x="166" y="83" text-anchor="middle" font-family="MS Gothic" font-size="11" fill="#1d4ed8">'a' + 'b' + 'c' → 自動マージ</text>
  <text x="166" y="106" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#475569">※ prohibitMergeUndo() で区切り制御</text>

  <!-- 右：複合操作（Undoブロック） -->
  <rect x="348" y="40" width="292" height="84" rx="6" fill="#f8fafc" stroke="#64748b" stroke-width="1.4"/>
  <text x="494" y="61" text-anchor="middle" font-family="MS Gothic" font-size="12" font-weight="bold" fill="#1e293b">複合操作（vi・一括置換・矩形・罫線）</text>
  <text x="494" y="83" text-anchor="middle" font-family="MS Gothic" font-size="11" font-weight="bold" fill="#047857">openBlock() ～ closeBlock()</text>
  <text x="494" y="106" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#475569">複数回の編集を 1 回の Undo 単位に集約</text>

  <!-- 上段 → UndoMgr 矢印 -->
  <line x1="166" y1="124" x2="166" y2="152" stroke="#475569" stroke-width="1.5"/>
  <polygon points="166,158 162,150 170,150" fill="#475569"/>
  <text x="174" y="144" font-family="MS Gothic" font-size="10" fill="#475569">履歴へ記録</text>

  <line x1="494" y1="124" x2="494" y2="152" stroke="#047857" stroke-width="1.5"/>
  <polygon points="494,158 490,150 498,150" fill="#047857"/>
  <text x="502" y="144" font-family="MS Gothic" font-size="10" fill="#047857">1 単位で記録</text>

  <!-- ================= 中段：UndoMgr 本体 ================= -->
  <rect x="20" y="158" width="620" height="218" rx="8" fill="#f8fafc" stroke="#1d4ed8" stroke-width="1.8"/>
  <text x="34" y="177" font-family="MS Gothic" font-size="13" font-weight="bold" fill="#1e3a8a">UndoMgr</text>

  <!-- 左サブ領域：アクション履歴 -->
  <rect x="34" y="186" width="352" height="176" rx="6" fill="#ffffff" stroke="#cbd5e1" stroke-width="1.2"/>
  <text x="44" y="202" font-family="MS Gothic" font-size="11" font-weight="bold" fill="#334155">アクション履歴（Undo / Redo 管理）</text>

  <!-- アクション1: ACT_INSERT -->
  <rect x="44" y="210" width="332" height="26" rx="4" fill="#eff6ff" stroke="#3b82f6" stroke-width="1.2"/>
  <text x="54" y="227" font-family="MS Gothic" font-size="10.5" fill="#1e3a8a">ACT_INSERT（連続入力マージ済み）</text>

  <!-- アクション2: ACT_DELETE -->
  <rect x="44" y="242" width="332" height="26" rx="4" fill="#fef2f2" stroke="#ef4444" stroke-width="1.2"/>
  <text x="54" y="259" font-family="MS Gothic" font-size="10.5" fill="#991b1b">ACT_DELETE（削除文字列を退避）</text>

  <!-- アクション3: Undoブロック -->
  <rect x="44" y="274" width="332" height="30" rx="4" fill="#ecfdf5" stroke="#10b981" stroke-width="1.8"/>
  <text x="54" y="293" font-family="MS Gothic" font-size="10.5" font-weight="bold" fill="#065f46">Undoブロック [ACT_REPLACE 等を集約]</text>

  <!-- 現在位置ライン -->
  <line x1="44" y1="315" x2="206" y2="315" stroke="#dc2626" stroke-width="1.6" stroke-dasharray="4,2"/>
  <text x="212" y="319" font-family="MS Gothic" font-size="10" font-weight="bold" fill="#dc2626">◀ 現在位置 (▲Undo/▼Redo)</text>

  <!-- アクション4: Redo待機 -->
  <rect x="44" y="326" width="332" height="26" rx="4" fill="#f8fafc" stroke="#94a3b8" stroke-width="1.2" stroke-dasharray="3,2"/>
  <text x="54" y="343" font-family="MS Gothic" font-size="10.5" fill="#64748b">Redo 待機中のアクション</text>

  <!-- アクション履歴 → 専用バッファ・LineState履歴 矢印 -->
  <line x1="386" y1="230" x2="412" y2="230" stroke="#d97706" stroke-width="1.5"/>
  <polygon points="418,230 410,226 410,234" fill="#d97706"/>

  <line x1="386" y1="323" x2="412" y2="323" stroke="#7c3aed" stroke-width="1.5"/>
  <polygon points="418,323 410,319 410,327" fill="#7c3aed"/>

  <!-- 右上サブ領域：専用文字列バッファ -->
  <rect x="418" y="194" width="206" height="72" rx="6" fill="#fffbeb" stroke="#d97706" stroke-width="1.4"/>
  <text x="521" y="216" text-anchor="middle" font-family="MS Gothic" font-size="12" font-weight="bold" fill="#92400e">専用文字列バッファ</text>
  <text x="521" y="236" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#78350f">削除・置換された文字列を</text>
  <text x="521" y="252" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#78350f">専用領域に保持・参照</text>

  <!-- 右下サブ領域：LineState 履歴 -->
  <rect x="418" y="284" width="206" height="78" rx="6" fill="#f5f3ff" stroke="#7c3aed" stroke-width="1.4"/>
  <text x="521" y="304" text-anchor="middle" font-family="MS Gothic" font-size="12" font-weight="bold" fill="#5b21b6">LineState 履歴</text>
  <text x="521" y="321" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#4c1d95">行ごとの編集状態を保持</text>

  <!-- LineState 3種チップ -->
  <rect x="428" y="332" width="58" height="20" rx="3" fill="#ffffff" stroke="#94a3b8" stroke-width="1"/>
  <text x="457" y="346" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#334155">未編集</text>

  <rect x="492" y="332" width="58" height="20" rx="3" fill="#fef08a" stroke="#ca8a04" stroke-width="1"/>
  <text x="521" y="346" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#854d0e">未保存</text>

  <rect x="556" y="332" width="58" height="20" rx="3" fill="#bbf7d0" stroke="#16a34a" stroke-width="1"/>
  <text x="585" y="346" text-anchor="middle" font-family="MS Gothic" font-size="10" fill="#166534">保存済</text>

  <!-- ================= 下段：Undo / Redo による復元 ================= -->

  <!-- UndoMgr → 下段 矢印 -->
  <line x1="203" y1="376" x2="203" y2="404" stroke="#334155" stroke-width="1.6"/>
  <polygon points="203,410 199,402 207,402" fill="#334155"/>
  <text x="211" y="396" font-family="MS Gothic" font-size="10" fill="#334155">Undo/Redo で本文復元</text>

  <line x1="521" y1="376" x2="521" y2="404" stroke="#7c3aed" stroke-width="1.6"/>
  <polygon points="521,410 517,402 525,402" fill="#7c3aed"/>
  <text x="529" y="396" font-family="MS Gothic" font-size="10" fill="#5b21b6">LineState を復元</text>

  <!-- 下段左：TextDocument 復元 -->
  <rect x="20" y="410" width="366" height="52" rx="6" fill="#f0fdfa" stroke="#0f766e" stroke-width="1.5"/>
  <text x="203" y="432" text-anchor="middle" font-family="MS Gothic" font-size="12" font-weight="bold" fill="#134e4a">TextDocument（テキスト本文）</text>
  <text x="203" y="450" text-anchor="middle" font-family="MS Gothic" font-size="10.5" fill="#115e59">挿入・削除・置換前の文字列を正確に復元</text>

  <!-- 下段右：行番号エリア強調復元 -->
  <rect x="406" y="410" width="234" height="52" rx="6" fill="#ffffff" stroke="#7c3aed" stroke-width="1.5"/>
  <text x="523" y="432" text-anchor="middle" font-family="MS Gothic" font-size="12" font-weight="bold" fill="#5b21b6">行番号エリアの強調表示</text>
  <text x="523" y="450" text-anchor="middle" font-family="MS Gothic" font-size="10.5" fill="#4c1d95">未編集・未保存・保存済みを復元</text>
</svg>
```
Figure: UndoMgrの内部構造と履歴管理の仕組み
### 1. LineMgr（論理行の管理）
　`LineMgr` は、テキスト本体（`gap_buffer<QChar>`）と、行開始位置・Markdown 行種別（`LineType`）・編集状態（`LineState`）を保持する論理行情報配列（`gap_buffer<LineInfo>`）を一元管理する。編集処理を必ず `LineMgr::insert` / `erase` 経由に統一することで、テキスト本体と改行インデックスの同期を常に保証している。
　また、編集時の行開始位置の更新には**遅延オフセット方式**を採用した。ギャップより後方の行開始位置は直接書き換えず、`m_offset` の加減算のみで $O(1)$ 更新し、ギャップ移動時に通過した行のみオフセットを実体化する。これにより、行開始位置の取得（`lineStartPos`）や、二分探索を用いた文字位置からの行番号検索（`lineAtPos`）を高速に実行できる。
### 1. ViewLineMgr（表示行・ダミー行の管理）
　`ViewLineMgr` は `LineMgr` を継承してウィンドウ幅に応じた折り返し後の表示行を管理する。半角 1・全角 2 とタブストップを考慮した文字幅計算および影響行のみを再ラップ（`rewrapLine`）する局所更新を行い、論理行ごとの表示行開始番号（`m_vStart`）にも `gap_buffer`＋遅延オフセット方式を採用して長文での高速追従を実現した。
　また、見出し・リスト・コードブロック等の折り畳み（`folded` / `hidden`）を表示行マップに統合しつつ、Diff 表示のダミー行・パディング行は実テキストを汚染せず `TextEdit` 側の仮想表示行マップ（`DiffDisplayRow`）で切り離して管理することで、行合わせと行間制御を両立している。
### 1. TextCursor
　`TextCursor` は、`QTextCursor` 互換のインタフェース（`position` / `anchor` / `MoveMode` / `MoveOperation` / `selectedText` 等）を備えることで、既存コードや `ViEngine` からの移行コストを低減した。また、`TextDocument` へ自動登録される仕組みを持ち、他の編集操作による挿入・削除に応じて位置とアンカーを自動的に調整する。
　カーソル移動においては、表示幅（半角単位）での目標カラム保持（上下移動時の列記憶）と、ひらがな・カタカナ・漢字・英数・記号といった日本語の文字種を考慮した単語移動を実現した。さらに選択機能では、通常の範囲選択に加え、矩形（BOX）選択および改行位置や EOF を超える仮想ボックス選択（`m_hasVirtualBox`）にも対応している。
### 1. MarkdownPreview
　`MarkdownPreview` は `QTextEdit` をベースとし、HTML の中間生成を介さず `TextDocument` を直接参照して自前パーサにより `QTextDocument` を直接構築する。更新処理には**インクリメンタル更新（`updateMarkdown`）**を採用しており、単一行編集・行分割・行連結・チェックボックス切替時は該当ブロックのみを局所更新するほか、大規模文書では非同期チャンク構築を行うことで高い応答性を維持している。
　また、ソース文字位置とプレビュー文字位置および装飾のネスト深さを 1 対 1 で記録する**双方向カーソル同期（`SyncSpan`）**を実装し、プレビュー上からのクリック移動・範囲選択・直接編集を実現した。さらに、`ViewLineMgr` の論理行・折り返し比率とブロック対応表を組み合わせた高精度な双方向スクロール同期に加え、ページレイアウトモードと印刷／PDF 出力のレイアウト統一も達成している。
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
