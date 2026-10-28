# Markdown 記法サンプル

この書類では、MD Editor が対応しているすべての記法を紹介します。左で編集すると右のプレビューにすぐ反映されます。左のアウトラインをクリックすると、その見出しへ移動します。

[TOC]

## 文字のスタイル

段落の中では **ボールド**、*イタリック*、***ボールドイタリック***、~~取り消し線~~、==ハイライト==、`インラインコード` が使えます。
行末にスペースを 2 つ入れると  
改行になります。日本語と**強調**を混ぜても大丈夫で、たとえば**「引用の要点」**のように書けます。

エスケープ：\*イタリックではない\*、\# 見出しではない。HTML 文字参照：&copy; &rarr; &hearts;

## 見出し

Setext 形式の見出し
-------------------

### 見出し 3
#### 見出し 4
##### 見出し 5
###### 見出し 6

## リンクとイメージ

- インラインリンク：[Markdown の公式説明](https://daringfireball.net/projects/markdown/ "Daring Fireball")
- 参照リンク：[CommonMark][cm] と [GFM]
- 自動リンク：<https://commonmark.org>、<someone@example.com>
- URL をそのまま：https://github.com や www.apple.com
- ページ内リンク：[「コード」へ戻る](#コード)

[cm]: https://commonmark.org "CommonMark"
[GFM]: https://github.github.com/gfm/

イメージ（イメージファイルをエディタにドラッグするか、スクリーンショットをそのままペーストします）：

![サンプルイメージ](https://www.apple.com/favicon.ico "Apple")

## リスト

1. 1 つ目
2. 2 つ目
   - 入れ子の箇条書き
   - リストの項目で Return キーを押すと続きが入力されます
     1. さらに深い階層
3. 3 つ目

- [x] 完了したタスク
- [ ] 未完了のタスク — プレビューのチェックボックスをクリックするとチェックできます
- [ ] Tab / Shift-Tab でインデントを変更

## 引用と注意書き

> これは引用です。
>
> > 引用は入れ子にできます。

> [!NOTE]
> GitHub 形式の注意書きです。

> [!TIP]
> NOTE、TIP、IMPORTANT、WARNING、CAUTION の 5 種類に対応しています。

> [!WARNING]
> 注意：保存していない変更があるウインドウを閉じると確認されます。

## コード

```c
#include <stdio.h>

/* コードブロックは構文がハイライトされます */
int main(void) {
    printf("Hello, Markdown!\n");
    return 0;
}
```

```python
def fib(n):
    # フィボナッチ数列
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a
```

    スペース 4 つでインデントしてもコードブロックになります

## 表

| 機能 | ショートカット | 説明 |
| :--- | :---: | ---: |
| ボールド | ⌘B | `**テキスト**` |
| イタリック | ⌘I | `*テキスト*` |
| リンク | ⌘K | `[テキスト](URL)` |
| 分割 / エディタ / プレビュー | ⌥⌘1 ~ 3 | 表示の切り替え |

## 数式

インライン数式は `$…$`：オイラーの等式 $e^{i\pi} + 1 = 0$、三平方の定理 $a^2 + b^2 = c^2$。$5 や $10 のような金額は数式として扱われません。

独立した数式は `$$…$$`：

$$
\int_{-\infty}^{\infty} e^{-x^2}\,dx = \sqrt{\pi}
\qquad
\sum_{n=1}^{\infty} \frac{1}{n^2} = \frac{\pi^2}{6}
$$

$$
f(x) = \begin{cases}
  x^2, & x \ge 0 \\
  -x,  & x < 0
\end{cases}
\qquad
A = \begin{pmatrix} a & b \\ c & d \end{pmatrix},\quad
\det A = ad - bc
$$

```` ```math ```` や ```` ```latex ```` のコードブロックも数式として表示されます：

```latex
\begin{aligned}
\nabla \cdot \mathbf{E} &= \frac{\rho}{\varepsilon_0} \\
\nabla \times \mathbf{B} &= \mu_0 \mathbf{J} + \mu_0 \varepsilon_0 \frac{\partial \mathbf{E}}{\partial t}
\end{aligned}
```

$$
\lim_{x \to 0} \frac{\sin x}{x} = 1, \qquad
\binom{n}{k} = \frac{n!}{k!\,(n-k)!}, \qquad
\mathbb{R}^n,\ \mathcal{L},\ \hat{x},\ \vec{v},\ \overline{AB}
$$

## 脚注

脚注はかんたんに書けます[^1]。ラベルに文字も使えます[^note]。

[^1]: これは 1 つ目の脚注です。
[^note]: 脚注は書類の最後にまとめて表示され、戻るリンクが付きます。

## 区切り線

---

## HTML

<details>
<summary>クリックして展開（HTML をそのまま）</summary>

<kbd>⌘</kbd> + <kbd>S</kbd> のような HTML タグも直接書けます。

</details>
