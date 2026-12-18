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

## メモの永続化ルール
- vivisuke から「メモして」「忘れないように」と指示された重要パス・制約・仕様は、会話内記憶にとどめず、必ず本ファイル（`C:\src\VS2026Qt6\viMarkdown\.agents\rules\vimarkdown.md`）へ追記して永続化すること。
