# `RichTextEdit` & `MarkdownPreviewProto` 設計書

## 1. 目的と基本方針

### 目的
現行 `MarkdownPreview : public QTextEdit` の構造的限界（ページ組版、脚注配置、BOX 直接編集、Fast Path 差分更新の複雑さ、高 DPI 印刷ズレ等）を根本解決するため、以下を新設する。
1. **`RichTextEdit`**（`QAbstractScrollArea` 派生）：`QTextEdit` と外向きウィジェット API 互換を持ち、内部にクリーンな独自ドキュメント・組版エンジンを備えたリッチテキストエディタ。
2. **`MarkdownPreviewProto : public RichTextEdit`**：`RichTextEdit` を用いた次世代 Markdown プレビュー。
3. **`Other > Test > RichTextEdit` メニュー**：現行 `MarkdownPreview` と `MarkdownPreviewProto` を実行時に切替可能にし、並行開発・比較検証を行う。

### 設計の大原則（厳守事項）
1. **互換性の線引き**
   * **外向き API（ウィジェット操作）は `QTextEdit` 互換**：`viewport()`, `verticalScrollBar()`, `copy()`, `selectAll()`, `setReadOnly()`, `print()`, ズーム、基本シグナル等。
   * **内部 API（`QTextDocument` / `QTextCursor` / `QTextTable` 等）の互換は作らない**：viMarkdown に最適な独自モデル（`RichDocument` / `RichBlock` / `RichCursor`）を設計する。
2. **`QTextLayout` の活用**
   * 1 行内の文字シェイピング・混在フォント描画・禁則・カーニング・サロゲートペア・ヒットテスト（`xToCursor` / `cursorToX`）は Qt 標準の `QTextLayout` を使用する。グリフ描画やシェイピング自体は自前実装しない。
3. **スコープの割り切り（Markdown＋組版特化）**
   * 無制限ネストの汎用 HTML ブラウザは目指さない（例：テーブルの中にテーブルの入れ子は非対象）。viMarkdown の全記法と印刷組版に最適化する。
4. **Single Source of Truth（Markdown ソース正）**
   * プレビュー内での直接編集・チェックボックス操作・IME 入力は、`SourceMap` 経由で必ずエディタ側（`TextEdit`）の Markdown ソースへ反映し、ソース変更から差分更新する単方向データフローを維持する。
5. **安全性・性能のベースライン**
   * `paintEvent` は可視範囲のみ走査する $O(\text{可視行数})$ 設計とする。
   * 描画パス内でのディスク I/O（`stat` 等）を禁止する。画像・SVG・MicroTeX はキャッシュ管理し、ドキュメント再構築時に不要リソースを解放する。
   * 非同期処理・コンテキストメニュー等での生ポインタ保持を禁止し、`QPointer` およびドキュメント世代番号（`uint64_t generation`）で UAF を防止する。
   * プラットフォーム分岐は `#ifdef _WIN32` に統一する（Windows / Linux / macOS ビルド互換）。

---

## 2. アーキテクチャとモジュール構成

```text
MainWindow
  └── IMarkdownPreview（共通インターフェース / 切替アダプタ）
        ├── MarkdownPreview      : public QTextEdit     （現行・安定版）
        └── MarkdownPreviewProto : public RichTextEdit  （新実装・Testメニューで切替）

RichTextEdit（QAbstractScrollArea 派生）
  ├── RichDocument       … ツリー型ドキュメントモデル＋SourceMap＋メタデータ
  ├── RichStyle          … 文字/段落書式、CSS(<style>/<div>/Pandoc span)解決、テーマ色
  ├── RichLayoutEngine   … QTextLayout ベースのブロック/テーブル/ページ組版・脚注配置
  ├── RichCursor         … ブロックパス＋文字オフセット、選択範囲、セル内カーソル
  └── RichExporter       … 論理座標ベースの印刷・印刷プレビュー・PDF・HTML・ODT出力
```

### 推奨ファイル分割（巨大ファイル化防止）
* `rich/RichStyle.h / .cpp`
* `rich/RichDocument.h / .cpp`
* `rich/RichCursor.h / .cpp`
* `rich/RichLayoutEngine.h / .cpp`
* `rich/RichTableLayout.h / .cpp`（テーブル計算は独立させる）
* `rich/RichPageLayout.h / .cpp`（ページネーション・脚注配置・ヘッダ/フッタ）
* `rich/RichTextEdit.h / .cpp`（ウィジェット・描画・入力・IME・D&D）
* `IMarkdownPreview.h`
* `MarkdownPreviewProto.h / .cpp`（Markdown → `RichDocument` 変換、EtoP/PtoE 同期、差分更新）

---

## 3. コアデータモデル（`RichDocument`）

### 3.1 ブロック階層
`RichDocument` はトップレベルブロック列 `std::vector<std::unique_ptr<RichBlock>>` と文書メタデータ（`<style>` CSS ルール、脚注辞書、ページ設定、見出し連番情報）を保持する。

各 `RichBlock` の共通フィールド：
* `uint64_t blockId`（安定 ID）
* `RichBlockType type`
* `int srcStartLine`, `int srcEndLine`（エディタ論理行範囲：同期・差分更新の基準）
* `RichBlockStyle style`（マージン、パディング、背景色、枠線、整列、`keepWithNext`、`pageBreakBefore` 等）
* `bool layoutDirty`（再レイアウト必要フラグ）
* `QRectF layoutRect`（レイアウト確定後の座標・サイズ：論理 pt/px 単位）

サポートする `RichBlockType`：
* `Paragraph`（通常段落、見出し H1〜H6、`::subtitle`、`::author`、所属、`::date`）
* `ListItem`（箇条書き・連番・チェックボックス、ネスト深さ、状態フラグ）
* `CodeBlock`（言語別シンタックスハイライト適用済みインライン列）
* `QuoteBlock`（子ブロック列を保持、またはネスト引用レベル）
* `BoxBlock`（`[]{options}`：**`QImage` 化を廃止し、ネイティブ枠＋子ブロック列として直接編集・チェックボックス・リストを動作させる**）
* `TableBlock`（GFM / CSV 表：複数行ヘッダ、`colSpan` / `rowSpan`、幅指定、ゼブラカラー、キャプション/フッタ、各セルは子ブロック列を保持）
* `MediaBlock`（画像 / SVG / MicroTeX ブロック数式 / 罫線ブロック：キャッシュ参照＋論理サイズ）
* `HorizontalRule` / `PageBreak`（`---`：ページレイアウト ON 時は改ページ扱い）
* `TocBlock`（`::toc depth=N`）

### 3.2 インライン表現と `SourceMap`
テキストを持つブロック（`Paragraph`, `ListItem`, `CodeBlock` 等）は以下を保持する：
* `QString displayText`：`QTextLayout` に直接渡す表示文字列。インライン画像・インライン数式（`$...$`）は `U+FFFC`（Object Replacement Character）を配置し、対応する `InlineObject` でメトリクスを管理する。
* `std::vector<InlineSpan> spans`：`(start, length, RichCharStyle)`（太字・斜体・取消線・コード・色・フォント・サイズ・上付き/下付き・リンク URL・脚注参照ID）。
* `SourceMap`：表示文字インデックス ⇔ Markdown ソース `(line, col)` の双方向マッピング。
  * 装飾記号（`**`, `*`, `` ` ``, `&amp;` 等）の境界を明示的に記録し、PtoE 同期・範囲選択削除・BS/Del 時に Markdown 構文記号を誤って破壊しない構造とする。

---

## 4. レイアウト ＆ ページ組版エンジン

### 4.1 座標系（高 DPI / 印刷完全非依存）
* レイアウト計算はすべて **論理単位（96 DPI 基準の論理 px、または pt）** で統一する。
* 画面描画時は `zoomFactor` と Qt の `devicePixelRatio` による変換のみ適用する。
* 印刷・PDF 出力時は `QPrinter` のページ座標へ論理単位のまま直接描画し、画面 DPI や画面フォントサイズ設定への依存を断ち切る。

### 4.2 行レイアウト（`QTextLayout`）
* `displayText` と `spans`（`QTextLayout::FormatRange` に変換）を用いて `QTextLayout` で折り返し計算を行う。
* インライン数式・インライン画像がある行は、ベースライン（ascent / descent）を考慮して行高さを拡張する。
* 上付き・下付き・脚注マーク（`*1`, `†`）はベースラインオフセットとフォント縮小で描画する。

### 4.3 テーブルレイアウト（`RichTableLayout`）
* 各列の最小幅・希望幅を計算し、幅指定（`width=...`）および利用可能幅に合わせて列幅を決定する。
* `<`（列連結）・`^`（行連結）の `colSpan` / `rowSpan` をレイアウト段階で解決する。
* ページ跨ぎが発生した場合、行単位で次ページへ分割する（可能なら複数行ヘッダの再描画にも対応）。

### 4.4 ページネーション ＆ 脚注配置（`RichPageLayout`）
* `PageLayoutMode == false`：連続スクロール配置（ビューポート幅に追従）。
* `PageLayoutMode == true`：
  * 用紙サイズ・向き・上下左右余白（mm 設定）から本文領域矩形を算出。ビューポートが横に広い場合はページを左右中央揃えで表示。
  * `keepWithNext`（見出し＋後続ブロック、リスト行＋継続行）を尊重してページ分割。
  * **脚注配置アルゴリズム**：
    1. 現在のページに配置されたブロック内の脚注参照（`^[...]`）を収集。
    2. 脚注ブロック群＋区切り罫線の必要高さ `footnoteHeight` を計算。
    3. 本文領域の有効高さ `bodyLimit = pageContentHeight - footnoteHeight` を更新し、溢れたブロック（およびそのブロックの脚注）を次ページへ送る。
    4. 収束するまで再計算（最大反復回数上限を設けて無限ループを防止）。
  * 最終ページもフルページ高さを確保し、ヘッダ／フッタ・ページ番号（`Page X / N`）を描画する。

---

## 5. 差分更新とテスト戦略

### 5.1 ブロック単位インクリメンタル更新
* エディタで変更されたソース行範囲 `[startLine, endLine]` に重なるブロック群のみ再パース・置換する。
* 構造全体に影響する変更（コードフェンス/BOX/テーブル開閉、`<style>`/`<div>`、見出し・`::toc`・脚注変更）を検知した場合は安全側へフォールバック（影響範囲拡大またはフル再構築）する。
* 変更ブロック以降のみ Y 座標とページ配置を再計算する。

### 5.2 必須テスト（開発初期から組み込む）
1. **Differential Testing**：編集操作ごとに「差分更新後の `RichDocument` / `LayoutRect`」と「フル再構築後の状態」が完全一致することを検証するテストハーネスを最初から実装する。
2. **既存 `CursorSync` テストの流用**：既存の EtoP / PtoE カーソル同期テストを `MarkdownPreviewProto` に対しても実行可能にする。
3. **単体テスト**：テーブル連結、ページ分割・脚注収束、サロゲートペア境界、IME 置換範囲クランプ。

---

## 6. 段階的実装マイルストーン（Neon Medium 向け作業計画）

一気に全機能を作らず、以下のフェーズ順に動作確認・テスト通過を積み上げる。

* **Phase 0：骨格・切替配線（3〜4 日）**
  * `IMarkdownPreview` 定義、空の `RichTextEdit` / `MarkdownPreviewProto` 作成。
  * `Other > Test > RichTextEdit` メニューで現行プレビューと切替可能にする（CMake / Visual Studio ビルド通過）。
* **Phase 1：基本モデル・インライン描画・スクロール同期（1.5〜2 週）**
  * `RichDocument` / `RichStyle` / `RichLayoutEngine`（`QTextLayout`）。
  * 段落・見出し（連番対応含む）・リスト・チェックボックス・引用・コードブロック・インライン装飾・リンクホバー・可視範囲描画・スクロール同期。
* **Phase 2：複雑ブロック要素（2 週）**
  * `TableBlock`（GFM/CSV・複数行ヘッダ・セル連結・キャプション）。
  * ネイティブ `BoxBlock`（`[]{options}`）、画像・SVG・MicroTeX 数式・罫線ブロック、`::toc` / `::subtitle` / `::author`（`^[...]`・`@[...]`）。
  * `<style>` / `<div>` / Pandoc span の CSS 継承。
* **Phase 3：ページ組版・印刷・エクスポート（1.5 週）**
  * `RichPageLayout`（ページ分割、`keepWithNext`、脚注領域収束、ヘッダ/フッタ、中央配置）。
  * 論理座標ベースの印刷・印刷プレビュー・PDF 出力（HTML/ODT は既存出力ロジックと接続または移植）。
* **Phase 4：カーソル・選択・IME・直接編集・双方向同期（1.5〜2 週）**
  * `RichCursor`、マウス選択・ダブルクリック単語選択、コピー、セル内・BOX 内カーソル移動。
  * IME プリエディット／再変換、チェックボックスクリック、`SourceMap` 経由のソース同期編集（EtoP / PtoE）。
* **Phase 5：差分更新・テスト網羅・安定化（アルファ期間接続）**
  * ブロック単位インクリメンタル更新、Differential Testing、既存 `CursorSync` テスト全パス、プロファイリング＆高速化。
