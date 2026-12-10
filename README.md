# MD Editor

原生 Markdown 阅读 / 编辑器，支持 macOS、iPadOS 和 Windows。三端共用 C 语言编写的 Markdown 核心。

- 三个平台共用纯 C 的 Markdown 解析器、LaTeX 转换器、语法高亮、翻译和预览资源。
- macOS 界面通过 Objective-C 运行时（`objc_msgSend`）调用 Cocoa，预览使用 WKWebView。
- Windows 界面使用 Win32 和 RichEdit，预览使用 WebView2。安装 WebView2 运行时后即可离线预览本地文档。
- iPadOS 界面使用 SwiftUI 和 UIKit，预览使用 WKWebView。

## 打包

在 macOS 上运行 `./tools/package.sh` 打包两版，也可传入 `ipad` 或 `mac` 只打包其中一版。产物保存在 `build/packages/`。

| 产物 | 内容 |
| --- | --- |
| `MDEditor-iPad-unsigned.ipa` | iPad 真机 Release 构建，使用标准的 `Payload/MDEditor.app` 目录，跳过签名和描述文件。需要 Xcode 和 XcodeGen。 |
| `MDEditor-macOS-<架构>.dmg` | 压缩磁盘映像，含 `make` 构建的 App 和 `Applications` 快捷方式。App 保留原构建的签名。 |

## macOS 版

### 构建与运行

需要 Xcode 或 Command Line Tools（`xcode-select --install`），支持 macOS 12 及以上版本。

```bash
make run
```

| 命令 | 作用 |
| --- | --- |
| `make` | 生成 `build/MDEditor.app` |
| `make run` | 构建并启动 |
| `make install` | 复制到 `/Applications` |
| `make test` | 解析器及两平台翻译测试（开启 ASan/UBSan） |
| `make selftest` | 驱动真实界面的自动化测试，截图保存在 `build/selftest/` |
| `make icon` | 重新生成 `mac/resources/AppIcon.icns` 和 `build/AppIcon.iconset`（需要 `brew install librsvg`） |
| `make cli` | 命令行转换工具：`build/mdrender file.md > file.html` |

也可以在终端用 `open -a build/MDEditor.app 文件.md` 打开文件，或者把 `.md` 文件拖到程序图标上。

### 功能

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
- 点击侧边栏大纲中的标题可跳转。当前章节随滚动高亮，空间足够时，选中项位于大纲可视区域从顶部往下约 61.8% 处（⌃⌘S 显示 / 隐藏侧边栏）。
- 列表自动续写：回车生成下一项（有序列表自动编号），在空项上回车结束列表
- Tab / ⇧Tab 调整列表缩进，⌘] / ⌘[ 缩进或反缩进多行
- 格式快捷键：⌘B 粗体、⌘I 斜体、⇧⌘X 删除线、⇧⌘H 高亮、⇧⌘C 行内代码、⌘K 链接、⌘1–⌘6 标题；列表、引用、代码块、表格、分隔线、目录在“格式”菜单里
- 工具栏的粗体、斜体、删除线、行内代码按钮会随光标 / 选区显示当前格式（按下状态），“格式”菜单对应项同时打勾；在已加粗的文字里再按一次 B 会去掉粗体，而不是再套一层
- 插入表格（⌥⌘T）会弹出对话框，输入列数和行数（不含表头，上限 30 列、200 行），下次会记住上次的大小
- 把图片或文件拖进编辑器，会自动插入相对路径链接；粘贴截图会保存到文稿旁的 `assets/` 目录并插入引用
- 在预览里勾选任务复选框，会同步修改源文本
- **查找与替换**：⌘F 查找，⌥⌘F 查找并替换。查找栏在三种视图下都能用：输入即搜索，编辑器和预览中的所有匹配都会高亮，并显示“第几个 / 共几个”；可选区分大小写（Aa）、全字匹配（ab）和正则表达式（.*，替换时可用 `$1`）。↩ / ⌘G 下一个，⇧↩ / ⇧⌘G 上一个，⌥⌘R 替换，⌥⇧⌘R 全部替换（一次即可撤销），⌘E 查找所选内容，Esc 关闭
- 撤销 / 重做。“显示 → 文字大小”（⌘= / ⌘- / ⌘0）调整编辑器、预览正文和代码的字号。
- “显示 → 页面缩放”（⌃⌘= / ⌃⌘- / ⌃⌘0）以 25%–500% 同时缩放编辑器和预览，包括图片、表格和间距。状态栏右侧可拖动滑块、点 − / +、滚轮调整、双击滑轨回到 100%，或点百分比选择预设与自定义值。在编辑器或预览上也可以按住 ⌘ 滚动，或用触控板捏合。页面缩放独立于文字大小，应用会记住两个设置。
- **首选项（⌘,）**，修改都立即生效，阅读位置保持不变：
  - 在 **文字** 中可分别调整编辑器、预览正文、标题和代码块的字体、字号和颜色。标题字号为相对大小 50%–200%。浅色和深色模式可分别设定文字颜色。代码块的字体和颜色同时用于编辑器与预览，标题颜色也用于编辑器，导出 HTML / PDF 时沿用相应设置。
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

### 在另一台 Mac 验证

把 `MDEditor.bundle` 复制到 Mac，克隆后在仓库根目录运行以下命令。已通过其他途径取得仓库时，直接运行 `make` 命令。

```sh
git clone MDEditor.bundle md-editor
cd md-editor
make test
make selftest
make run
```

`make selftest` 还需要 `python3`，会启动临时本地 HTTP 服务，报告和截图保存在 `build/selftest/`。在 `make run` 启动的窗口中，用包含图片和表格的长文档验证分栏、仅编辑器和仅预览三种模式。检查页面缩放和文字大小各自生效，中途缩放时阅读位置保持，100% 能复位，新窗口和重启后的窗口能恢复上次倍率。

## Windows 版

### 运行和安装

Windows 构建目标为 x64。在 Windows 10 或 Windows 11 上，解压 `MDEditor-windows-x64.zip` 后打开 `MDEditor\MDEditor.exe`。移动程序时请复制整个 `MDEditor` 文件夹，确保 `resources\` 和 EXE 在同一层。也可以把 Markdown 文件拖到 EXE 上，或以文件路径作为参数启动。

预览、PDF 导出和打印需要 Microsoft Edge WebView2 Runtime。若预览提示缺少运行时，可安装 Microsoft 提供的 Evergreen Runtime。离线安装选择 x64 的 Evergreen Standalone Installer。[下载 WebView2 Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section)

### 从源码构建

安装 Visual Studio 2022 或 Build Tools for Visual Studio 2022，勾选“使用 C++ 的桌面开发”，安装 MSVC x64/x86 编译工具和 Windows SDK。从仓库根目录在 PowerShell 或命令提示符运行下列命令。脚本会定位编译工具，首次构建时从 NuGet 下载 WebView2 SDK 到 `build\win\webview2\`。`test` 可直接运行，无需下载 WebView2 SDK。

```bat
.\win\build.bat
.\win\build.bat run
.\win\build.bat test
.\win\build.bat dist
```

| 命令 | 作用 |
| --- | --- |
| `win\build.bat` | 生成 `build\win\MDEditor\MDEditor.exe` 并复制运行资源 |
| `win\build.bat run` | 构建并启动 |
| `win\build.bat test` | 运行 Markdown 解析器和两平台翻译测试 |
| `win\build.bat dist` | 构建并生成 `build\win\MDEditor-windows-x64.zip` |

### 功能与快捷键

Windows 版支持文件 / 文件夹 / 网址打开、文件夹自动刷新、文档大纲、同步滚动和选区、列表续写、格式工具栏、正则查找与替换、表格 / 链接 / 图片插入、拖入文件、粘贴截图、任务复选框、HTML / PDF 导出、打印、深色模式、四种界面语言和多窗口。高级字体设置、背景颜色和强调色设置、自定义快捷键、标签页和接力由 macOS 版提供。

在「显示 → 文字颜色…」中可分别设置浅色和深色模式下的编辑器、预览正文、标题和代码块颜色。空间足够时，大纲将选中项保持在可视区域从顶部往下约 61.8% 处。

| 操作 | 快捷键 |
| --- | --- |
| 打开文件夹 / 打开网址 | `Ctrl+Shift+O` / `Ctrl+L` |
| 仅编辑器 / 分栏 / 仅预览 | `Ctrl+Alt+1` / `Ctrl+Alt+2` / `Ctrl+Alt+3` |
| 切换侧栏 / 同步滚动 | `Ctrl+Alt+S` / `Ctrl+Alt+Y` |
| 查找 / 替换 | `Ctrl+F` / `Ctrl+H` |
| 下一个 / 上一个匹配 | `F3` / `Shift+F3` |
| 放大 / 缩小 / 恢复文字大小 | `Ctrl+=` / `Ctrl+-` / `Ctrl+0` |
| 放大 / 缩小 / 恢复页面缩放 | `Ctrl+Shift+=` / `Ctrl+Shift+-` / `Ctrl+Shift+0` |
| 进入或退出全屏 | `F11` |

“显示 → 文字大小”调整字号。“显示 → 页面缩放”以 25%–500% 缩放整个页面，包括图片、表格和间距。在编辑器或预览中按住 Ctrl 滚动滚轮可同步调整两边。状态栏右下角可以拖动滑块、点 − / + 跳到相邻的 10% 刻度、滚轮调整，或者点百分比选择预设和自定义倍率。滑块中点为 100%，双击滑轨可复位。触控设备上的预览捏合还可以触发 WebView2 的独立视口放大。文字大小和页面缩放都保存在 `HKCU\Software\MDEditor`。[WebView2 的捏合行为](https://learn.microsoft.com/en-us/microsoft-edge/webview2/reference/win32/icorewebview2settings5)

Windows 的图标已随源码提供。若要更新图标，先在 macOS 上运行 `make icon` 生成 `build/AppIcon.iconset`，再用 Windows PowerShell 运行 `powershell -File win\tools\make_ico.ps1`，生成 `win/resources/AppIcon.ico`。

## iPad 版

iPad 版使用 SwiftUI、UIKit 和 WKWebView，与桌面版共用 Markdown 核心和预览资源。支持 iPadOS 18 及以上。安装 Xcode 和 XcodeGen 后，运行 `make ipad-project` 生成 `ipad/MDEditor.xcodeproj`，可在 Xcode 中选择配对的设备构建运行。`make ipad-run` 在模拟器中运行，`make ipad-test` 在 Mac 上运行 iPad 编辑命令测试。

在“显示”菜单中使用放大、缩小和实际大小，或按 ⌘= / ⌘- / ⌘0，可同时调整编辑器、预览和代码块的字号。更多功能和构建命令见 [iPad 版说明](ipad/README.md)。

**连续互通（Handoff），双向**：在 Mac 上打开 iCloud 云盘里的 Markdown 文件时，iPad 的 Dock / App 切换器里会出现接力图标，点一下即可在 iPad 版打开同一个文件，并滚到 Mac 窗口当前显示的位置；反过来，iPad 版里正在看的 iCloud 云盘文件，也会出现在 Mac 的程序坞里，点一下就在 Mac 上打开并停在同一行（文件还没下载到这台 Mac 时会先从 iCloud 下载）。通过“打开网址…”打开、还没存成本地文件的文稿也能双向接力：传递的是下载地址和阅读位置，另一台设备会重新下载并停在同一行（已经开着同一网址且没改过的窗口会直接复用）。存成本地文件后按文件处理：存在 iCloud 云盘里就继续接力，存在别处就不再接力。两台设备需登录同一 Apple 账户并打开“接力”。

接力只对 MD Editor 自己打开的文件有效。如果在访达里双击 .md 文件打开的是别的 App（例如 Xcode），请先选择“MD Editor → 设为 Markdown 文件的默认应用”（菜单项打勾表示已是默认）。

接力要求两边的 App 由同一开发者团队签名，而且签名里要带团队 entitlement（`mac/resources/MDEditor.entitlements`），macOS 只有在 App 内嵌了对应的描述文件（provisioning profile）时才允许这样签名的 App 启动。

- 用 Makefile 中 `SIGN_ID`（默认 `Apple Development: aloxhydrogen@icloud.com (K7S738U5U9)`，团队 `RP988NK65J`）对应的本机证书签名，可以用 `make SIGN_ID="…"` 换成别的证书；
- 在 `~/Library/Developer/Xcode/UserData/Provisioning Profiles` 里找 `RP988NK65J.local.mdeditor.app` 的未过期描述文件（`mac/tools/find_profile.sh`），找到就嵌入为 `Contents/embedded.provisionprofile` 并带 entitlements 签名；
- 找不到描述文件时只用证书签名、不带 entitlements（App 照常可用，只是不能接力）；连证书也没有时退回临时签名（ad hoc）。

描述文件含本机设备号，不放进仓库。免费开发者团队的描述文件 **7 天就过期**：过期后运行 `make profile`（用 `mac/tools/profile-helper` 这个小工程让 Xcode 重新生成，需要已安装 XcodeGen 并在 Xcode 里登录 Apple 账户），它会重新签名，然后再 `make install`。已安装的 App 内嵌的描述文件过期后，macOS 可能拒绝启动它，届时同样重新 `make profile && make install` 即可。用 `codesign -d --entitlements - /Applications/MDEditor.app` 可以查看签名里的 entitlements。

## 代码结构

```
Makefile           macOS 和 iPadOS 的构建、测试和签名入口
mac/               Cocoa 界面、应用包资源、签名工具、界面自测
ipad/              iPadOS 界面、XcodeGen 工程定义和编辑命令测试
win/               Win32 + RichEdit + WebView2 界面、构建脚本、图标和清单
shared/src/        Markdown 解析、LaTeX → MathML、语法高亮、翻译、缩放档位和字符串缓冲区
shared/resources/  预览 CSS / JS、示例文档和图标设计稿
shared/tests/      解析器和翻译测试
shared/tools/      Markdown 转 HTML 的命令行工具源码
tools/package.sh   打包 iPad IPA 和 macOS DMG
```

三端在同一仓库并行维护。平台界面改动放在 `mac/`、`ipad/` 或 `win/`，共用行为和资源放在 `shared/`。修改共用部分时可运行 `make test`、`make ipad-test` 和 `win\build.bat test`，再在各自平台构建运行。

## 图标

图标以“マークダウン”为主体，参照 Apple 的 macOS 图标模板设计：1024×1024 画布，主体为 824×824 的连续曲率圆角矩形（圆角半径 185.4，平滑度 60%），带 10 px 偏移、30% 透明度的投影和顶部高光。文字已转换为路径，不依赖本机字体。按照苹果对小尺寸图标的建议，16–64 px 使用简化图案“マ↓”，128 px 及以上显示完整文字。iPad 版的图标也由这份设计稿（`shared/resources/icon/AppIcon.svg`）生成，运行 `make ipad-icon` 可重新生成 iPad 图标。
