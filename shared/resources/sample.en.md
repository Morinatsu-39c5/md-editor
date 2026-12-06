# Markdown Syntax Sample

This document shows all the syntax MD Editor supports. Edit on the left and see the live preview on the right; click a heading in the outline on the left to jump to it.

[TOC]

## Text Styles

A paragraph can use **bold**, *italic*, ***bold italic***, ~~strikethrough~~, ==highlight== and `inline code`.
Two spaces at the end of a line  
force a line break. Emphasis works next to other text too, like this **“key quote”**.

Escapes: \*not italic\*, \# not a heading. HTML entities: &copy; &rarr; &hearts;

## Headings

Setext-style heading
--------------------

### Heading 3
#### Heading 4
##### Heading 5
###### Heading 6

## Links and Images

- Inline link: [About Markdown](https://daringfireball.net/projects/markdown/ "Daring Fireball")
- Reference links: [CommonMark][cm] and [GFM]
- Autolinks: <https://commonmark.org>, <someone@example.com>
- Bare URLs: https://github.com or www.apple.com
- Jump within the page: [back to “Code”](#code)

[cm]: https://commonmark.org "CommonMark"
[GFM]: https://github.github.com/gfm/

Images (drag an image file into the editor, or just paste a screenshot):

![Sample image](https://www.apple.com/favicon.ico "Apple")

## Lists

1. First item
2. Second item
   - A nested bulleted list
   - Press Return in a list item to continue the list
     1. One level deeper
3. Third item

- [x] A finished task
- [ ] An open task — click the checkbox in the preview to tick it
- [ ] Press Tab / Shift-Tab to change the indent

## Quotes and Alerts

> This is a quote.
>
> > Quotes can be nested.

> [!NOTE]
> This is a GitHub-style alert.

> [!TIP]
> Five kinds are supported: NOTE, TIP, IMPORTANT, WARNING and CAUTION.

> [!WARNING]
> Note: you are asked about unsaved changes when you close a window.

## Code

```c
#include <stdio.h>

/* code blocks are syntax highlighted */
int main(void) {
    printf("Hello, Markdown!\n");
    return 0;
}
```

```python
def fib(n):
    # Fibonacci numbers
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a
```

    Indenting by four spaces also makes a code block

## Tables

| Feature | Shortcut | Notes |
| :--- | :---: | ---: |
| Bold | ⌘B | `**text**` |
| Italic | ⌘I | `*text*` |
| Link | ⌘K | `[text](url)` |
| Split / Editor / Preview | ⌥⌘1 ~ 3 | Switch views |

## Math

Inline math uses `$…$`: Euler's identity $e^{i\pi} + 1 = 0$, Pythagoras $a^2 + b^2 = c^2$. Prices like $5 and $10 are not taken as math.

Display math uses `$$…$$`:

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

```` ```math ```` or ```` ```latex ```` code blocks are shown as math too:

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

## Footnotes

Footnotes are easy[^1], and labels can be words[^note].

[^1]: This is the first footnote.
[^note]: Footnotes are collected at the end of the document, with links back.

## Horizontal Rule

---

## HTML

<details>
<summary>Click to expand (plain HTML)</summary>

You can write HTML tags such as <kbd>⌘</kbd> + <kbd>S</kbd> directly.

</details>
