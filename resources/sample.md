# Markdown 语法示例

这份文档演示了 MD Editor 支持的全部语法。左边编辑，右边实时预览；点击左侧大纲可以跳转到对应标题。

[TOC]

## 文字样式

普通段落中可以使用 **粗体**、*斜体*、***粗斜体***、~~删除线~~、==高亮== 和 `行内代码`。
行尾两个空格  
可以强制换行。中文与**强调**混排也没有问题，比如这是**“引用的重点”**。

转义字符：\*不是斜体\*、\# 不是标题。HTML 实体：&copy; &rarr; &hearts;

## 标题

Setext 风格的标题
-----------------

### 三级标题
#### 四级标题
##### 五级标题
###### 六级标题

## 链接与图片

- 行内链接：[Markdown 官方说明](https://daringfireball.net/projects/markdown/ "Daring Fireball")
- 引用式链接：[CommonMark][cm] 和 [GFM]
- 自动链接：<https://commonmark.org> 、<someone@example.com>
- 裸网址：https://github.com 或 www.apple.com
- 页内跳转：[回到“代码”一节](#代码)

[cm]: https://commonmark.org "CommonMark"
[GFM]: https://github.github.com/gfm/

图片（把图片文件拖进编辑器，或直接粘贴截图即可插入）：

![示例图片](https://www.apple.com/favicon.ico "Apple")

## 列表

1. 第一项
2. 第二项
   - 嵌套的无序列表
   - 在列表项里按回车会自动续写
     1. 更深一层
3. 第三项

- [x] 已完成的任务
- [ ] 未完成的任务 —— 在预览里点击复选框可以直接勾选
- [ ] 按 Tab / Shift-Tab 调整缩进

## 引用与提示框

> 这是一段引用。
>
> > 引用可以嵌套。

> [!NOTE]
> 这是一个 GitHub 风格的提示框。

> [!TIP]
> 支持 NOTE、TIP、IMPORTANT、WARNING、CAUTION 五种类型。

> [!WARNING]
> 注意：未保存的修改在关闭窗口时会提示。

## 代码

```c
#include <stdio.h>

/* 代码块支持语法高亮 */
int main(void) {
    printf("Hello, Markdown!\n");
    return 0;
}
```

```python
def fib(n):
    # 斐波那契数列
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a
```

    缩进四个空格同样是代码块

## 表格

| 功能 | 快捷键 | 说明 |
| :--- | :---: | ---: |
| 粗体 | ⌘B | `**文字**` |
| 斜体 | ⌘I | `*文字*` |
| 链接 | ⌘K | `[文字](网址)` |
| 分栏 / 编辑 / 预览 | ⌥⌘1 ~ 3 | 切换视图 |

## 数学公式

行内公式用 `$…$`：欧拉公式 $e^{i\pi} + 1 = 0$，勾股定理 $a^2 + b^2 = c^2$。像 $5 和 $10 这样的价格不会被当成公式。

独立公式用 `$$…$$`：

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

```` ```math ```` 或 ```` ```latex ```` 代码块也会显示为公式：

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

脚注写法很简单[^1]，也可以使用文字标签[^note]。

[^1]: 这是第一个脚注。
[^note]: 脚注内容会集中显示在文末，并带有返回链接。

## 分隔线

---

## HTML

<details>
<summary>点击展开（原生 HTML）</summary>

可以直接书写 <kbd>⌘</kbd> + <kbd>S</kbd> 这样的 HTML 标签。

</details>
