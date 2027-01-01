::lang=ja
::pagelayout=ON
::columns=2
::justify=ON
::table-style=booktabs
::table-align=center
# viMarkdownにおける:br:学術論文・学会予稿向けレイアウト機能の実装
::subtitle ―本稿の執筆・組版を例として―
::author vivisuke@[Visual Software Laboratory] Gemini@[Google] ChatGPT@[OpenAI] Claude@[Anthropic]
:::abstract
Markdown エディタである viMarkdown に学術論文・学会予稿向けレイアウト機能を実装した。文書情報、多段組み、見出し・図表・参考文献の自動採番、数式・脚注、日本語組版機能に加え、差分確認機能も備え、本稿のような 2 段組予稿を効率よく作成できる。
:::
## 1. はじめに
　学術論文や学会予稿の作成には従来 LaTeX やワープロソフトが用いられてきた。しかし LaTeX は高品質な組版が可能な一方、記法や環境構築の習得コストが高い。またワープロソフトは直感的に操作できる反面、独自形式のため `grep` や ripgrep による高速な横断検索や Git での差分・バージョン管理が行いにくい。
　これに対し Markdown{@ref:Markdown} はプレーンテキストベースの軽量マークアップ言語であり、構造化文書を簡潔に記述でき、検索性やバージョン管理との親和性も高い。そこで本稿では、自作の Markdown エディタ viMarkdown に実装した学術文書向けレイアウト機能の概要と実装を報告する。従来ツールとの比較を{@tbl:comp}に示す。
Table: 従来ツールと viMarkdown の比較{#tbl:comp}
```csv
比較項目,LaTeX,ワープロ,viMarkdown
習得の容易さ,△,◎,◎
検索・Git管理,◎,×,◎
学術組版,◎,△,○
リアルタイム性,△,◎,◎
差分表示・出力,○,△,◎
```
## 1. レイアウト機能
### 1. 文書情報
　タイトルは `# タイトル` で中央揃えされ、サブタイトルは `::subtitle 文字列`、著者は `::author 名前@[所属]` で記述する（所属は記号「†」で対応付けられる）。アブストラクトは `:::abstract` 〜 `:::` 内に記述し、本文幅の 80% で中央配置される。
### 1. ページレイアウト
　`::columns=2` のように最大 4 段組まで指定できる。用紙サイズや余白、ページ番号を含むヘッダ・フッタは設定ダイアログの「印刷/PDF」タブから細かく設定可能である。また、`::lang=en` を指定することで英語論文向けの図表ラベルへ切り替えられる。
### 1. 学術文書要素
　見出し自動連番、図表・参考文献の自動採番と相互参照、数式、脚注^[該当段の下部に補足説明を自動表示]に対応した。
　「## 1. 見出し」と記述すると階層に応じた番号が自動付与される。図表は「Figure:」「Table:」で番号が自動採番され、末尾に「\{#fig:名前\}」「\{#tbl:名前\}」を定義すると本文の「\{@fig:名前\}」「\{@tbl:名前\}」から参照できる。参考文献も「\{#ref:名前\}」で「\[1\]」…と自動採番され、「\{@ref:名前\}」で上付き引用できる。
　数式は TeX 記法を用い、「\$数式\$」でインライン数式（例：$\zeta(s) = \sum_{n=1}^{\infty} \frac{1}{n^s} = \prod_{p} \frac{1}{1 - p^{-s}}$）を、「$$」行で挟みブロック数式を表現でき（例：{@eq:equ}）、生成 AI の併用で複雑な式も容易に書ける。
$$
i\hbar \frac{\partial}{\partial t}\Psi(\mathbf{r}, t) = \left[ -\frac{\hbar^2}{2m}\nabla^2 + U(\mathbf{r}, t) \right] \Psi(\mathbf{r}, t)
$${#eq:equ}
<!--Figure: 時間依存シュレディンガー方程式{#eq:equ}-->
脚注は「\^\[脚注テキスト\]」で記述し、ページ末へ自動配置される。主な拡張記法を{@tbl:fmt}に示す。
Table: 主な拡張記法一覧{#tbl:fmt}
```csv
機能,記法
言語指定,::lang=ja / en
ページ表示,::pagelayout=ON
段組み指定,::columns=2
著者・所属,::author 名前@[所属]
アブストラクト,:::abstract 〜 :::
見出し自動連番,## 1. 見出し
図採番・参照,\{#fig:id\} / \{@fig:id\}
表採番・参照,\{#tbl:id\} / \{@tbl:id\}
式採番・参照,\{#eq:id\} / \{@eq:id\}
参考文献・引用,\{#ref:id\} / \{@ref:id\}
脚注,\^[補足テキスト]
```
### 1. 日本語向け組版機能
　紙面の美しさと可読性を高めるため、日本語組版機能{@ref:W3C}{@ref:JISX}を実装した。両端揃えでは TeX と同様の Knuth–Plass アルゴリズム{@ref:KnuthPlass}を導入し、複数行にわたって空白を最適に分散させることで、全体のバランスがとれた美しい行レイアウトを実現した。また、行末に収まらない句読点を欄外へ送る「句読点ぶら下げ」、連続約物を詰める「行末連続約物半角」、日本語・英数字間に間隔を空ける「和欧間空白」により、和欧混植文書の視認性を高めている。
## 1. 実装
　Qt 標準の `QTextEdit` は単一段の連続文書を前提としており、多段組、段抜き配置、最終ページの段高均等化、ページ単位の脚注配置を直接実現しにくい。また内部の行分割・均等割付は欧文主眼であり、日本語組版の細かな制御も困難であった。
　そこで viMarkdown では `QAbstractScrollArea` を基底とする独自エディタ（`RichTextEdit`）を実装した。文字整形やフォントフォールバックには Qt の `QTextLayout`{@ref:QTextLayout}を活用しつつ、ブロック配置・ページ分割・行内文字配置を独自制御する設計とした。これにより多段組と段抜きの混在、ページ末脚注、JIS X 4051 等に沿った日本語組版を実現し、さらにブロック単位差分更新・遅延レイアウトによる高速なリアルタイムプレビューと双方向カーソル同期・直接編集も両立している。
　加えて、論文の推敲や共著時の変更確認を支援するため、Myers アルゴリズム{@ref:Myers}に基づく差分（diff）比較表示機能も検証している。
## 1. 評価・考察（本稿の執筆を例に）
　有効性検証のため本稿自体を viMarkdown で執筆・組版した結果、学会予稿に必要な要素を一通り無理なく表現できることを確認した。体裁調整に煩わされず快適に執筆できた。
## 1. まとめと今後の課題
　本稿では viMarkdown における学術論文・学会予稿向けレイアウト機能の実装を述べ、本稿自身の作成を通じてその実用性を確認した。今後の課題として、ルビ（振り仮名）機能、段別の脚注配置、英語論文向けハイフネーションの強化などが挙げられる。
## 謝辞
　本稿の構成・校正および検証にあたり、各社生成 AI より多くの助言を得た。ここに深く感謝の意を表する。
## 参考文献
{#ref:Markdown} John Gruber: Markdown,
   https://daringfireball.net/projects/markdown/
{#ref:W3C} W3C: 日本語組版処理の要件（Requirements for Japanese Text Layout）,
  https://www.w3.org/TR/jlreq/
{#ref:JISX} JIS X 4051:2004: 日本語文書の組版方法（2004年改訂版）
{#ref:KnuthPlass} Donald E. Knuth and Michael F. Plass:
  Breaking Paragraphs into Lines, Software: 
  Practice and Experience, Vol. 11, No. 11,
  pp. 1119–1184 (1981).
  https://doi.org/10.1002/spe.4380111102
{#ref:QTextLayout} The Qt Company: QTextLayout Class, Qt Documentation,
  https://doc.qt.io/qt-6/qtextlayout.html
{#ref:Myers} Eugene W. Myers: An O(ND) Difference Algorithm and Its Variations,
  Algorithmica, Vol. 1, No. 2, pp. 251–266 (1986).