::lang=en
::pagelayout=ON
::columns=2
::justify=ON
::table-style=booktabs
::table-align=center
::linespacing=0
# [Implementation of Layout Features for Academic Papers:br:and Conference Proceedings in viMarkdown]{style="font-size: 17pt;"}
::subtitle —A Case Study Using This Paper—
::author vivisuke@[Visual Software Laboratory] Gemini@[Google] ChatGPT@[OpenAI] Claude@[Anthropic]
:::abstract
We implemented layout features tailored for academic papers and conference proceedings in viMarkdown, a Markdown editor. Equipped with document metadata, multi-column layouts, automatic numbering for headings, figures, tables, and references, mathematical equations, footnotes, and Japanese typesetting capabilities, viMarkdown enables the easy creation of two-column proceedings such as this paper.
:::
## 1. Introduction
Academic papers and conference proceedings have traditionally been authored using LaTeX or word processors. While LaTeX produces high-quality typesetting, it entails a steep learning curve for its syntax and environment setup. Conversely, word processors offer intuitive operation, but their proprietary file formats hinder cross-file searching with `grep` and diff/version control with Git.
In contrast, Markdown{@ref:Markdown} is a lightweight, plain-text markup language offering concise authoring with high compatibility for search and version control. We report the overview and implementation of academic layout features in our custom editor, viMarkdown ({@tbl:comp}).
Table: Comparison with conventional tools{#tbl:comp}
```csv
Criteria,LaTeX,Word Proc.,viMarkdown
Ease of learning,Fair,Great,Great
Search & Git,Great,Poor,Great
Typesetting,Great,Good,Good
Real-time preview,Fair,Great,Great
```
## 1. Layout Features
### 1. Document Metadata
The title is centered using `# Title`, the subtitle is specified with `::subtitle text`, and authors are defined via `::author Name@[Affiliation]` (affiliations are linked using the “†” symbol). The abstract is enclosed between `:::abstract` and `:::`, and is centered at 75% of the body width.
### 1. Page Layout
Up to four columns can be specified, such as `::columns=2`. Paper size, margins, and headers/footers including page numbers can be configured from the “Print/PDF” tab in the settings dialog.
### 1. Academic Document Elements
The editor supports automatic heading numbering, automatic numbering and cross-referencing for figures, tables, and references, mathematical equations, and footnotes^[Supplementary notes displayed at the bottom of the page].
Writing “## 1. Heading” assigns hierarchical numbers automatically. Figures and tables are auto-numbered via “Figure:” and “Table:”; appending “\{#fig:name\}” or “\{#tbl:name\}” enables references via “\{@fig:name\}” or “\{@tbl:name\}”. References use “\{#ref:name\}” (“\[1\]”) and superscript “\{@ref:name\}”.
Mathematical formulas use TeX notation: inline equations (e.g., $\zeta(s) = \sum_{n=1}^{\infty} \frac{1}{n^s} = \prod_{p} \frac{1}{1 - p^{-s}}$) use “\$formula\$”, and block equations ({@eq:equ}) use “$$” lines; complex formulas are easily written with generative AI.
$$
i\hbar \frac{\partial}{\partial t}\Psi(\mathbf{r}, t) = \left[ -\frac{\hbar^2}{2m}\nabla^2 + V(\mathbf{r}, t) \right] \Psi(\mathbf{r}, t)
$${#eq:equ}
<!--Figure: Schrödinger equation{#eq:equ}-->
Footnotes are written as “\^\[footnote text\]” and automatically placed at the bottom of the page. Major extended syntaxes are summarized in {@tbl:fmt}.
Table: Summary of major extended syntaxes{#tbl:fmt}
```csv
Feature,Syntax
Page layout view,::pagelayout=ON
Multi-column,::columns=2
Subtitle,::subtitle text
Author/Affiliation,::author Name@[Affil.]
Abstract,:::abstract ... :::
Auto heading num.,## 1. Heading
Figure num./ref.,\{#fig:id\} / \{@fig:id\}
Table num./ref.,\{#tbl:id\} / \{@tbl:id\}
Eq. num./ref.,\{#eq:id\} / \{@eq:id\}
Reference/Citation,\{#ref:id\} / \{@ref:id\}
Footnote,\^[footnote text]
```
### 1. Japanese Typesetting Features
To enhance visual aesthetics and readability, we implemented Japanese typesetting features{@ref:W3C}{@ref:JISX}. Justification adopts the Knuth–Plass algorithm{@ref:KnuthPlass} to optimally balance spacing across lines. Furthermore, hanging punctuation, consecutive punctuation compression at line ends, and Japanese–Latin spacing improve mixed-script legibility.
## 1. Implementation
Qt's standard `QTextEdit` assumes a single-column continuous document, making multi-column layouts, spanning blocks, final-page column balancing, and per-page footnotes difficult. Its Western-oriented line breaking and justification also hinder integrating Japanese rules such as hanging punctuation and Japanese–Latin spacing.
Therefore, we built a custom editor (`RichTextEdit`) on `QAbstractScrollArea`, using `QTextLayout`{@ref:QTextLayout} for shaping and font fallback while directly controlling block layout, pagination, and glyph positioning. This enables JIS X 4051 typesetting, fast preview via incremental/lazy layout, cursor sync, and direct editing.
## 1. Evaluation and Discussion
To evaluate effectiveness, we authored and typeset this paper itself using viMarkdown, confirming that proceedings elements can be expressed smoothly. Instant verification of typeset output alongside concise Markdown syntax enabled comfortable writing without layout distractions.
## 1. Conclusion and Future Work
In this paper, we described academic layout features in viMarkdown and confirmed their practicality through authoring this paper. Future work includes ruby annotations (*furigana*) for general documents and humanities papers.
## Acknowledgments
We thank generative AI models from various organizations for their valuable advice on structuring and proofreading.
## References
{#ref:Markdown} John Gruber: Markdown,
   https://daringfireball.net/projects/markdown/
{#ref:W3C} W3C: Requirements for Japanese Text Layout,
  https://www.w3.org/TR/jlreq/
{#ref:JISX} JIS X 4051:2004: Formatting Rules for Japanese Documents (2004).
{#ref:KnuthPlass} Donald E. Knuth and Michael F. Plass:
  Breaking Paragraphs into Lines, Software: 
  Practice and Experience, Vol. 11, No. 11,
  pp. 1119–1184 (1981).
  https://doi.org/10.1002/spe.4380111102
{#ref:QTextLayout} The Qt Company: QTextLayout Class, Qt Documentation,
  https://doc.qt.io/qt-6/qtextlayout.html