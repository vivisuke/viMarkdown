
# viMarkdown エディタのために:br:TextEdit を自前実装してみた
::subtitle -- visual Markdown Editor --
::author vivisuke@[Visual Software Laboratory], Neon@[Google]

## 目次
::toc depth=3
## はじめに
- viMarkdown: エディタ＋プレビュー 方式
- エディタは QPlainTextEdit 派生クラス
- 行間を空けられない、ダミー行挿入が想定されていない
- ダミー行はdiff表示に必須であり、超絶技巧的実装が必要であり、数々のバグに悩まされた
- TextEdit を自前実装することで、上記を一気に解決できた
- 本稿では、TextEdit のデータ構造・アルゴリズムについて解説し、
- 自前実装 TextEdit のパフォーマンス計測結果についても言及する
## QPlainTextEdit 派生クラスの限界
- やりたいこと：行間制御、diff 表示のためのダミー行挿入
- QPlainTextEdit（QTextDocument）の仕様上の制約
- 超絶技巧的実装のつらみと発生したバグ
- → QPlainTextEdit に対応する TextEdit クラスを実装
## TextEdit アーキテクチャ
### 全体構成（クラス設計と責務分担）
- TextEdit を中心とした各マネージャの全体図
### バッファデータ構造とgap_buffer
- テキストエディタにおいて、テキストデータを保持・管理する部分を「バッファ」と呼ぶ
- テキストエディタのバッファ構造の選択肢と gap_buffer 採用理由
- gap_buffer の実装とアルゴリズム
### TextEdit
### UndoMgr
- Undo/Redo の設計
### LineMgr（論理行の管理）
- 改行位置・論理行の管理方法
### ViewLineMgr表示行・ダミー行の管理）
- 論理行と表示行の分離
- ダミー行挿入・行間制御の実現方法
### TextCursor
- カーソル管理・選択範囲
- QPlainTextEdit とのインタフェース互換性
### MarkdownPreview
- 自前実装したことでプレビュー同期・diff 表示がどうシンプルになったか
## TextEdit パフォーマンス計測結果
- 計測環境・計測条件
- QPlainTextEdit との比較（ピーステーブルも？）
- 文書先頭での文字挿入・削除
- 文書末尾での文字挿入・削除
- 全置換
- 多数編集後のランダムアクセス
## まとめ
- 自前実装して得られた成果と振り返り
- 今後の展望
