# Markdown 語法範例

這份文件示範了 MD Editor 支援的全部語法。左邊編輯，右邊即時預覽；點一下左側大綱可以跳到對應的標題。

[TOC]

## 文字樣式

一般段落中可以使用 **粗體**、*斜體*、***粗斜體***、~~刪除線~~、==螢光標示== 和 `行內程式碼`。
行尾兩個空格  
可以強制換行。中文與**強調**混排也沒有問題，比如這是**「引用的重點」**。

跳脫字元：\*不是斜體\*、\# 不是標題。HTML 實體：&copy; &rarr; &hearts;

## 標題

Setext 風格的標題
-----------------

### 三級標題
#### 四級標題
##### 五級標題
###### 六級標題

## 連結與影像

- 行內連結：[Markdown 官方說明](https://daringfireball.net/projects/markdown/ "Daring Fireball")
- 參照式連結：[CommonMark][cm] 和 [GFM]
- 自動連結：<https://commonmark.org>、<someone@example.com>
- 直接寫網址：https://github.com 或 www.apple.com
- 頁內跳轉：[回到「程式碼」一節](#程式碼)

[cm]: https://commonmark.org "CommonMark"
[GFM]: https://github.github.com/gfm/

影像（把影像檔拖進編輯器，或直接貼上截圖即可插入）：

![範例影像](https://www.apple.com/favicon.ico "Apple")

## 列表

1. 第一項
2. 第二項
   - 巢狀的項目符號列表
   - 在列表項目中按 Return 會自動接續
     1. 更深一層
3. 第三項

- [x] 已完成的待辦事項
- [ ] 未完成的待辦事項 —— 在預覽中點一下核取方塊就能勾選
- [ ] 按 Tab / Shift-Tab 調整縮排

## 引用與提示框

> 這是一段引用。
>
> > 引用可以巢狀。

> [!NOTE]
> 這是一個 GitHub 風格的提示框。

> [!TIP]
> 支援 NOTE、TIP、IMPORTANT、WARNING、CAUTION 五種類型。

> [!WARNING]
> 注意：關閉視窗時，尚未儲存的變更會先詢問。

## 程式碼

```c
#include <stdio.h>

/* 程式碼區塊支援語法突顯 */
int main(void) {
    printf("Hello, Markdown!\n");
    return 0;
}
```

```python
def fib(n):
    # 費氏數列
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a
```

    縮排四個空格同樣是程式碼區塊

## 表格

| 功能 | 快速鍵 | 說明 |
| :--- | :---: | ---: |
| 粗體 | ⌘B | `**文字**` |
| 斜體 | ⌘I | `*文字*` |
| 連結 | ⌘K | `[文字](網址)` |
| 分欄 / 編輯 / 預覽 | ⌥⌘1 ~ 3 | 切換顯示方式 |

## 數學公式

行內公式用 `$…$`：歐拉公式 $e^{i\pi} + 1 = 0$，畢氏定理 $a^2 + b^2 = c^2$。像 $5 和 $10 這樣的價格不會被當成公式。

獨立公式用 `$$…$$`：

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

```` ```math ```` 或 ```` ```latex ```` 程式碼區塊也會顯示為公式：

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

## 註腳

註腳寫法很簡單[^1]，也可以使用文字標籤[^note]。

[^1]: 這是第一個註腳。
[^note]: 註腳會集中顯示在文末，並附有返回連結。

## 分隔線

---

## HTML

<details>
<summary>點一下展開（原生 HTML）</summary>

可以直接書寫 <kbd>⌘</kbd> + <kbd>S</kbd> 這樣的 HTML 標籤。

</details>
