# viMarkdown エディタのために TextEdit を自前実装してみた

## 目次
::toc{depth=3}

## はじめに
- viMarkdown: エディタ＋プレビュー 方式
- エディタは QPlainTextEdit 派生クラス
- 行間を空けれない、ダミー行挿入が想定されていない
- ダミー行はdiff表示に必須であり、超絶技巧的実装が必要であり、数々のバグに悩まされた
- TextEdit を自前実装することで、上記を一気に解決できた
- 本稿では、TextEdit のデータ構造・アルゴリズムについて解説し、
- 自前実装 TextEdit のパフォーマンス計測結果についても言及する

## QPlainTextEdit 派生クラスの限界
## TextEdit アーキテクチャ
### バッファデータ構造
- テキストエディタにおいて、テキストデータを保持・管理する部分を「バッファ」と呼ぶ
### gap_buffer
### TextEdit
### UndoMgr
### LineMgr
### ViewLineMgr
### TextCursor
### MarkdownPreview
## TextEdit パフォーマンス計測結果
- QPlainTextEdit との比較（ピーステーブルも？）
- 文書先頭での文字挿入・削除
- 文書末尾での文字挿入・削除
- 全置換
- 多数編集後のランダムアクセス
## まとめ

