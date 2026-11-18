# MD Editor

用 **C 语言**编写的 macOS 原生 Markdown 阅读 / 编辑器。

- Markdown 解析器是纯 C99（`src/markdown.c`），不依赖任何第三方库。
- 界面通过 Objective-C 运行时（`objc_msgSend`）直接调用 Cocoa，全部是 C 代码，没有 `.m` 文件。
- 预览使用系统自带的 WKWebView，可以离线使用。

## 构建与运行

需要 Xcode 或 Command Line Tools（`xcode-select --install`），支持 macOS 12 及以上版本。

```bash
make run
```

| 命令 | 作用 |
| --- | --- |
| `make` | 生成 `build/MDEditor.app` |
| `make run` | 构建并启动 |
| `make install` | 复制到 `/Applications` |
| `make test` | 解析器单元测试（开启 ASan/UBSan） |
| `make selftest` | 驱动真实界面的自动化测试，截图保存在 `build/selftest/` |
| `make icon` | 用 SVG 设计稿重新生成 `resources/AppIcon.icns`（需要 `brew install librsvg`） |
| `make cli` | 命令行转换工具：`build/mdrender file.md > file.html` |

也可以在终端用 `open -a build/MDEditor.app 文件.md` 打开文件，或者把 `.md` 文件拖到程序图标上。

## 功能

**文件夹（类似 VS Code）**
- “文件 → 打开文件夹…”（⇧⌘O），或把文件夹拖到程序图标上；最近使用菜单里也会列出文件夹
- 侧边栏分为上下两部分：上面是资源管理器，下面是当前文档的大纲，中间的分隔线可以拖动
- 资源管理器只显示 Markdown 文件和包含 Markdown 的文件夹（空文件夹也会显示），隐藏文件和 `node_modules` 会被跳过；文件夹排在前面，按自然顺序排列（2 排在 10 前面）
- 单击文件即可在当前窗口打开（有未存储的更改时会先提示），单击文件夹展开或折叠；当前文件会高亮，并自动展开所在的文件夹；侧边栏在窗口未激活时也能直接点击
- 其他程序在文件夹中新建、删除或重命名文件后，列表会自动更新（使用 FSEvents），已展开的文件夹保持展开
- 标题栏的按钮可以新建文件、新建文件夹、全部折叠；右键菜单还可以重命名、在访达中显示、移到废纸篓。重命名或删除正在编辑的文件时，窗口会跟着更新
- 如果文件夹里有 README.md，打开文件夹时会自动打开它

**在线文件**
- “文件 → 打开网址…”（⌘L）输入 http / https 网址即可打开网上的 Markdown 文件；剪贴板里有网址时会自动填入，省略 `https://` 也可以
- GitHub（`/blob/`）和 GitLab（`/-/blob/`）的文件页面会自动换成原始文件
- 文档里的相对路径图片和链接按网址所在目录解析；点击指向其他 `.md` 的网络链接，会直接在本程序中打开
- 打开后可以直接编辑；存储时会弹出存储位置面板（默认使用网址中的文件名），存好后就成为普通的本地文件
- 下载失败（如 404）、不是文本或超过 20 MB 时会在窗口上提示原因

**编辑**
- 编辑器内 Markdown 语法高亮，支持深色模式
- 实时预览；分栏时双向同步滚动：滚动左边，右边跟随，滚动右边，左边也会跟随（大文档同样流畅）
- 三种视图：仅编辑器、分栏、仅预览（阅读模式），快捷键 ⌥⌘1 / 2 / 3
- 在仅预览（阅读模式）下，选中预览中的文字后按 ⌘B / ⌘I / ⇧⌘X 等，会直接对原文中对应的文字设置格式
- 侧边栏大纲：点击标题跳转，当前章节会随滚动高亮（⌃⌘S 显示 / 隐藏侧边栏）
- 列表自动续写：回车生成下一项（有序列表自动编号），在空项上回车结束列表
- Tab / ⇧Tab 调整列表缩进，⌘] / ⌘[ 缩进或反缩进多行
- 格式快捷键：⌘B 粗体、⌘I 斜体、⇧⌘X 删除线、⇧⌘H 高亮、⇧⌘C 行内代码、⌘K 链接、⌘1–⌘6 标题；列表、引用、代码块、表格、分隔线、目录在“格式”菜单里
- 工具栏的粗体、斜体、删除线、行内代码按钮会随光标 / 选区显示当前格式（按下状态），“格式”菜单对应项同时打勾；在已加粗的文字里再按一次 B 会去掉粗体，而不是再套一层
- 插入表格（⌥⌘T）会弹出对话框，输入列数和行数（不含表头，上限 30 列、200 行），下次会记住上次的大小
- 把图片或文件拖进编辑器，会自动插入相对路径链接；粘贴截图会保存到文稿旁的 `assets/` 目录并插入引用
- 在预览里勾选任务复选框，会同步修改源文本
- **查找与替换**：⌘F 查找，⌥⌘F 查找并替换。查找栏在三种视图下都能用：输入即搜索，编辑器和预览中的所有匹配都会高亮，并显示“第几个 / 共几个”；可选区分大小写（Aa）、全字匹配（ab）和正则表达式（.*，替换时可用 `$1`）。↩ / ⌘G 下一个，⇧↩ / ⇧⌘G 上一个，⌥⌘R 替换，⌥⇧⌘R 全部替换（一次即可撤销），⌘E 查找所选内容，Esc 关闭
- 撤销 / 重做、放大 / 缩小（⌘= / ⌘- / ⌘0，同时调整编辑器、预览和代码块的字号）
- **首选项（⌘,）**，修改都立即生效，阅读位置保持不变：
  - **文字**：编辑器、预览正文、标题、代码块各自的字体、字号（标题为相对大小 50%–200%）和颜色；代码块的字体和颜色同时用于编辑器和预览，标题颜色也用于编辑器；导出 HTML / PDF 时沿用
  - **外观**：跟随系统 / 浅色 / 深色；背景透明度（0–70%，可透过窗口背景看到桌面，文字保持不透明，导出不受影响）；背景颜色；强调色（链接、编辑器中的标题、侧边栏当前项）
  - **快捷键**：列出菜单里的所有命令，点按快捷键后直接按下新的组合键即可修改（Delete 清除，Esc 取消），可以搜索命令；已被其他命令使用的组合键会自动从原命令移除并提示；工具栏按钮的提示文字会跟着显示新的快捷键。原来没有快捷键的命令也加上了默认值，如目录 ⌃⌘T、同步滚动 ⌥⌘Y
  - **语言**：跟随系统（默认）、简体中文、繁體中文、日本語、English，菜单、工具栏、侧边栏和对话框立即切换；“帮助 → Markdown 语法示例”也有对应语言的版本。文件对话框等由 macOS 提供的文字在下次打开 App 时切换
- 多窗口和标签页；关闭有未存储更改的窗口时会提示；有“最近使用的文件”菜单
- 自动识别 UTF-8 / GB18030 等编码

**导出**：HTML（自带样式和代码高亮的独立文件）、PDF（自动分页）、打印

**Markdown 语法**（兼容 CommonMark 和 GitHub Flavored Markdown）
- ATX / Setext 标题（自动生成锚点）、段落、硬换行
- 粗体、斜体、`~~删除线~~`、`==高亮==`、行内代码、转义字符、HTML 实体
- 围栏代码块（预览中按语言高亮）、缩进代码块
- 嵌套引用，以及 GitHub 提示框 `> [!NOTE]`、`[!TIP]`、`[!IMPORTANT]`、`[!WARNING]`、`[!CAUTION]`
- 有序、无序、任务列表（支持嵌套，区分紧凑和松散列表）
- 表格（支持对齐方式）
- 行内链接、引用式链接、自动链接、裸网址；图片
- 脚注 `[^1]`、目录 `[TOC]`、原生 HTML 块和行内 HTML
- **LaTeX 数学公式**：行内 `$…$`，独立公式 `$$…$$`，或 ```` ```math ```` / ```` ```latex ```` / ```` ```tex ```` 代码块（含 `\documentclass` 等的完整 LaTeX 文档源码仍按代码显示）。公式由内置的 C 转换器转为 MathML，用系统自带的 STIX Two Math 字体排版，无需联网，导出 HTML / PDF 时也会保留。支持上下标、分数、根号、希腊字母和常用符号、求和 / 积分 / 极限、`\left…\right`、重音符号、`\mathbb` / `\mathcal` 等字体、矩阵、`cases`、`aligned`、`array`、`\text`、颜色、`\boxed` 等。像“$5 和 $10”这样的价格不会被误认为公式；无法识别的命令会用红色标出

“帮助 → Markdown 语法示例”里有一份完整的演示文档。

## Windows 版

`win/` 是 Windows 版：同样用 C 编写，直接调用 Win32 API。Markdown 解析、LaTeX 公式、编辑器语法高亮和界面翻译与 Mac 版共用 `src/` 中的同一份代码（`src/app.c` 除外），预览的 CSS / JS 和示例文档也共用 `resources/`。

- 编辑器是系统自带的 RichEdit 控件（支持输入法、撤销 / 重做），预览是 Microsoft Edge WebView2（Windows 11 自带，Windows 10 一般也已安装）
- 支持：文件 / 文件夹（资源管理器、自动刷新）/ 网址打开，大纲，三种视图和双向同步滚动，选区同步，列表续写，格式快捷键与工具栏状态，查找与替换（含正则），插入表格 / 链接 / 图片，拖入文件、粘贴截图（保存到 `assets/`），任务复选框，导出 HTML / PDF，打印，深色模式，四种界面语言，多窗口
- 暂不支持：首选项窗口（字体、颜色、透明度、自定义快捷键）、标签页、接力（Handoff）

**构建**：需要 Visual Studio 2022 或“Build Tools for Visual Studio 2022”（勾选“使用 C++ 的桌面开发”）。第一次构建会从 nuget.org 下载 WebView2 SDK。

```bat
win\build.bat        :: 生成 build\win\MDEditor\MDEditor.exe
win\build.bat run    :: 构建并启动
win\build.bat test   :: 解析器和翻译表测试
win\build.bat dist   :: 打包为 build\win\MDEditor-windows-x64.zip
```

`MDEditor.exe` 需要和旁边的 `resources\` 文件夹放在一起。设置保存在注册表 `HKCU\Software\MDEditor`。Windows 快捷键用 Ctrl 代替 ⌘、Alt 代替 ⌥（例如分栏 Ctrl+Alt+2，替换 Ctrl+H，查找下一个 F3，全屏 F11）。

图标 `resources/AppIcon.ico` 由 `make icon` 生成的 `build/AppIcon.iconset` 打包而成：`powershell -File tools\make_ico.ps1`。

## iPad 版

iPad 版已移到单独的仓库 `../マークダウン-iPad`。它复制了这里的 `src/`（除 `app.c`）和 `resources/` 中的共用文件，两边各自维护。

**连续互通（Handoff），双向**：在 Mac 上打开 iCloud 云盘里的 Markdown 文件时，iPad 的 Dock / App 切换器里会出现接力图标，点一下即可在 iPad 版打开同一个文件，并滚到 Mac 窗口当前显示的位置；反过来，iPad 版里正在看的 iCloud 云盘文件，也会出现在 Mac 的程序坞里，点一下就在 Mac 上打开并停在同一行（文件还没下载到这台 Mac 时会先从 iCloud 下载）。通过“打开网址…”打开、还没存成本地文件的文稿也能双向接力：传递的是下载地址和阅读位置，另一台设备会重新下载并停在同一行（已经开着同一网址且没改过的窗口会直接复用）。存成本地文件后按文件处理：存在 iCloud 云盘里就继续接力，存在别处就不再接力。两台设备需登录同一 Apple 账户并打开“接力”。

接力只对 MD Editor 自己打开的文件有效。如果在访达里双击 .md 文件打开的是别的 App（例如 Xcode），请先选择“MD Editor → 设为 Markdown 文件的默认应用”（菜单项打勾表示已是默认）。

接力要求两边的 App 由同一开发者团队签名，而且签名里要带团队 entitlement（`resources/MDEditor.entitlements`），macOS 只有在 App 内嵌了对应的描述文件（provisioning profile）时才允许这样签名的 App 启动。`make` 的做法：

- 用 Makefile 中 `SIGN_ID`（默认 `Apple Development: aloxhydrogen@icloud.com (K7S738U5U9)`，团队 `RP988NK65J`）对应的本机证书签名，可以用 `make SIGN_ID="…"` 换成别的证书；
- 在 `~/Library/Developer/Xcode/UserData/Provisioning Profiles` 里找 `RP988NK65J.local.mdeditor.app` 的未过期描述文件（`tools/find_profile.sh`），找到就嵌入为 `Contents/embedded.provisionprofile` 并带 entitlements 签名；
- 找不到描述文件时只用证书签名、不带 entitlements（App 照常可用，只是不能接力）；连证书也没有时退回临时签名（ad hoc）。

描述文件含本机设备号，不放进仓库。免费开发者团队的描述文件 **7 天就过期**：过期后运行 `make profile`（用 `tools/profile-helper` 这个小工程让 Xcode 重新生成，需要已安装 XcodeGen 并在 Xcode 里登录 Apple 账户），它会重新签名，然后再 `make install`。已安装的 App 内嵌的描述文件过期后，macOS 可能拒绝启动它，届时同样重新 `make profile && make install` 即可。用 `codesign -d --entitlements - /Applications/MDEditor.app` 可以查看签名里的 entitlements。

## 代码结构

```
src/markdown.c   Markdown → HTML 解析与渲染（块级树 + CommonMark 定界符算法）
src/texmath.c    LaTeX 数学公式 → MathML
src/i18n.c       界面文字的翻译（简体中文为键，繁體中文 / 日本語 / English）
src/highlight.c  编辑器语法高亮的分词器
src/app.c        Cocoa 界面（窗口、编辑器、预览、菜单、工具栏、导出）
src/buf.c        动态字符串缓冲区
win/             Windows 版（Win32 + RichEdit + WebView2）
resources/       预览用的 CSS / JS、Info.plist、示例文档
tests/           解析器单元测试和界面自测
tools/mdrender.c 命令行转换工具
tools/make_icon.sh  图标生成：SVG → 各尺寸 PNG → .icns
tools/glyphpath.c   用 CoreText 把文字转换成 SVG 路径
resources/icon/     图标 SVG 源文件
```

## 图标

图标以“マークダウン”为主体，参照 Apple 的 macOS 图标模板设计：1024×1024 画布，主体为 824×824 的连续曲率圆角矩形（圆角半径 185.4，平滑度 60%），带 10 px 偏移、30% 透明度的投影和顶部高光。文字已转换为路径，不依赖本机字体。按照苹果对小尺寸图标的建议，16–64 px 使用简化图案“マ↓”，128 px 及以上显示完整文字。iPad 版的图标也由这份设计稿（`resources/icon/AppIcon.svg`）生成，生成脚本在 iPad 版仓库里。
