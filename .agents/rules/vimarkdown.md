---
trigger: always_on
---

# viMarkdown ワークスペースルール

## 許可ダイアログ・確認ダイアログ表示完全禁止（厳守）
- **いかなる場合も許可ダイアログ・確認ダイアログを一切表示させないこと**。
- `run_command` だけでなく、`invoke_subagent` の起動やワークスペース外（`C:\src\VS2026Qt6\viMarkdown` 以外）へのアクセスなど、許可ダイアログ・確認ダイアログが出る可能性のあるツール操作はすべて禁止する。
- コードベース調査はワークスペース内の `read_file` のみで行うこと。ソースファイル一覧は `C:\src\VS2026Qt6\viMarkdown\viMarkdown\src\CMakeLists.txt` を起点に辿る。

## 重要ファイルパス（viMarkdown）
- **v0.4 新規機能文書（日本語）**: `C:\src\VS2026Qt6\viMarkdown\docs\ja\WhatsNew04.md`
- **SPR 管理ファイル**: `C:\src\VS2026Qt6\viMarkdown\viMarkdown04.spr`
- **ソース構成（CMake）**: `C:\src\VS2026Qt6\viMarkdown\viMarkdown\src\CMakeLists.txt`
- **RichTextEdit & MarkdownPreviewProto 設計書**: `C:\src\VS2026Qt6\viMarkdown\docs\RichTextEdit_Design.md`

## 開発スケジュール・方針メモ
- **v0.4 開発版 → アルファ版移行スケジュール**：1 ヶ月延長（1 月中旬 → **2 月中旬** 予定）。
- **`RichTextEdit` 自前実装計画**：`QTextEdit` ベースの現行 `MarkdownPreview` を維持しつつ、`QAbstractScrollArea` 派生の `RichTextEdit` および `MarkdownPreviewProto` を段階的（Phase 0〜5）に新設し、`Other > Test > RichTextEdit` メニューで切替・比較検証しながら進める（詳細は `docs/RichTextEdit_Design.md` を参照）。

## メモの永続化ルール
- vivisuke から「メモして」「忘れないように」と指示された重要パス・制約・仕様は、会話内記憶にとどめず、必ず本ファイル（`C:\src\VS2026Qt6\viMarkdown\.agents\rules\vimarkdown.md`）へ追記して永続化すること。
