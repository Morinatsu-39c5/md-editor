/* i18n.c — UI translations: Simplified Chinese (the keys), Traditional Chinese,
 * Japanese and English. Wording follows each language's macOS conventions. */
#include "i18n.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const char *s[LANG_COUNT]; /* zh-Hans (key), zh-Hant, ja, en */
} Tr;

static const Tr TABLE[] = {
    /* app menu */
    {{"关于 MD Editor", "關於 MD Editor", "MD Editor について", "About MD Editor"}},
    {{"首选项…", "偏好設定…", "環境設定…", "Preferences…"}},
    {{"设为 Markdown 文件的默认应用", "設為 Markdown 檔案的預設 App", "Markdown ファイルのデフォルト App にする", "Make Default App for Markdown Files"}},
    {{"MD Editor 已是 Markdown 文件的默认应用。", "MD Editor 已是 Markdown 檔案的預設 App。", "MD Editor が Markdown ファイルのデフォルト App になりました。",
      "MD Editor is now the default app for Markdown files."}},
    {{"无法设为默认应用。", "無法設為預設 App。", "デフォルト App にできませんでした。", "Couldn’t make MD Editor the default app."}},
    {{"在 iCloud 云盘中找不到“%s”。", "在 iCloud 雲碟中找不到「%s」。", "iCloud Drive に“%s”が見つかりません。", "“%s” couldn’t be found in iCloud Drive."}},
    {{"无法从 iCloud 云盘下载“%s”。", "無法從 iCloud 雲碟下載「%s」。", "iCloud Drive から“%s”をダウンロードできませんでした。", "Couldn’t download “%s” from iCloud Drive."}},
    {{"服务", "服務", "サービス", "Services"}},
    {{"隐藏 MD Editor", "隱藏 MD Editor", "MD Editor を非表示", "Hide MD Editor"}},
    {{"隐藏其他", "隱藏其他", "ほかを非表示", "Hide Others"}},
    {{"全部显示", "全部顯示", "すべてを表示", "Show All"}},
    {{"退出 MD Editor", "結束 MD Editor", "MD Editor を終了", "Quit MD Editor"}},
    /* file menu */
    {{"文件", "檔案", "ファイル", "File"}},
    {{"新建", "新增", "新規", "New"}},
    {{"打开…", "打開…", "開く…", "Open…"}},
    {{"打开文件夹…", "打開檔案夾…", "フォルダを開く…", "Open Folder…"}},
    {{"打开最近使用", "打開最近使用過的", "最近使った項目を開く", "Open Recent"}},
    {{"打开网址…", "打開網址…", "URL を開く…", "Open URL…"}},
    {{"打开网址", "打開網址", "URL を開く", "Open URL"}},
    {{"输入 Markdown 文件的网址。GitHub 和 GitLab 的文件页面会自动换成原始文件。", "輸入 Markdown 檔案的網址。GitHub 和 GitLab 的檔案頁面會自動換成原始檔案。",
      "Markdown ファイルの URL を入力してください。GitHub と GitLab のファイルページは自動的に元のファイルに置き換わります。",
      "Enter the URL of a Markdown file. GitHub and GitLab file pages are replaced by the raw file."}},
    {{"网址无效。", "網址無效。", "URL が正しくありません。", "The URL isn’t valid."}},
    {{"请输入以 http:// 或 https:// 开头的网址。", "請輸入以 http:// 或 https:// 開頭的網址。", "http:// または https:// で始まる URL を入力してください。",
      "Enter a URL that starts with http:// or https://."}},
    {{"正在下载…", "正在下載…", "ダウンロード中…", "Downloading…"}},
    {{"无法下载“%s”。", "無法下載「%s」。", "“%s”をダウンロードできませんでした。", "Couldn’t download “%s”."}},
    {{"服务器返回了错误 %ld。", "伺服器傳回了錯誤 %ld。", "サーバからエラー %ld が返されました。", "The server returned error %ld."}},
    {{"文件太大（超过 20 MB）。", "檔案太大（超過 20 MB）。", "ファイルが大きすぎます（20 MB 超）。", "The file is too large (over 20 MB)."}},
    {{"这不是文本文件。", "這不是文字檔案。", "テキストファイルではありません。", "This isn’t a text file."}},
    {{"清除菜单", "清除選單", "メニューを消去", "Clear Menu"}},
    {{"关闭", "關閉", "閉じる", "Close"}},
    {{"存储…", "儲存…", "保存…", "Save…"}},
    {{"存储为…", "儲存為…", "別名で保存…", "Save As…"}},
    {{"复原到上次存储的版本", "回復到上次儲存的版本", "最後に保存した状態に戻す", "Revert to Saved"}},
    {{"导出 HTML…", "輸出 HTML…", "HTML を書き出す…", "Export HTML…"}},
    {{"导出 PDF…", "輸出 PDF…", "PDF を書き出す…", "Export PDF…"}},
    {{"打印…", "列印…", "プリント…", "Print…"}},
    /* edit menu */
    {{"编辑", "編輯", "編集", "Edit"}},
    {{"撤销", "還原", "取り消す", "Undo"}},
    {{"重做", "重做", "やり直す", "Redo"}},
    {{"剪切", "剪下", "カット", "Cut"}},
    {{"拷贝", "拷貝", "コピー", "Copy"}},
    {{"粘贴", "貼上", "ペースト", "Paste"}},
    {{"粘贴并匹配样式", "貼上並符合樣式", "ペーストしてスタイルを合わせる", "Paste and Match Style"}},
    {{"删除", "刪除", "削除", "Delete"}},
    {{"全选", "全選", "すべてを選択", "Select All"}},
    {{"查找", "尋找", "検索", "Find"}},
    {{"查找…", "尋找…", "検索…", "Find…"}},
    {{"查找并替换…", "尋找與取代…", "検索と置換…", "Find and Replace…"}},
    {{"查找下一个", "尋找下一個", "次を検索", "Find Next"}},
    {{"查找上一个", "尋找上一個", "前を検索", "Find Previous"}},
    {{"使用所选内容查找", "使用所選內容尋找", "選択部分で検索", "Use Selection for Find"}},
    {{"跳到所选内容", "跳至所選內容", "選択部分へジャンプ", "Jump to Selection"}},
    {{"替换", "取代", "置換", "Replace"}},
    {{"全部替换", "全部取代", "すべてを置換", "Replace All"}},
    {{"上一个", "上一個", "前へ", "Previous"}},
    {{"下一个", "下一個", "次へ", "Next"}},
    {{"区分大小写", "區分大小寫", "大文字と小文字を区別", "Match Case"}},
    {{"全字匹配", "全字匹配", "単語単位", "Whole Word"}},
    {{"正则表达式", "正規表示式", "正規表現", "Regular Expression"}},
    {{"正则表达式无效", "正規表示式無效", "正規表現が正しくありません", "Invalid Pattern"}},
    {{"无结果", "沒有結果", "見つかりません", "No Results"}},
    {{"已替换 %ld 处", "已取代 %ld 處", "%ld 件を置換", "Replaced %ld"}},
    /* format menu and toolbar */
    {{"格式", "格式", "フォーマット", "Format"}},
    {{"粗体", "粗體", "ボールド", "Bold"}},
    {{"斜体", "斜體", "イタリック", "Italic"}},
    {{"删除线", "刪除線", "取り消し線", "Strikethrough"}},
    {{"高亮", "螢光標示", "ハイライト", "Highlight"}},
    {{"行内代码", "行內程式碼", "インラインコード", "Inline Code"}},
    {{"链接", "連結", "リンク", "Link"}},
    {{"图片", "影像", "イメージ", "Image"}},
    {{"图片…", "影像…", "イメージ…", "Image…"}},
    {{"标题", "標題", "見出し", "Heading"}},
    {{"正文", "內文", "本文", "Body"}},
    {{"标题 %d", "標題 %d", "見出し %d", "Heading %d"}},
    {{"标题 1", "標題 1", "見出し 1", "Heading 1"}},
    {{"标题 2", "標題 2", "見出し 2", "Heading 2"}},
    {{"标题 3", "標題 3", "見出し 3", "Heading 3"}},
    {{"标题 4", "標題 4", "見出し 4", "Heading 4"}},
    {{"标题 5", "標題 5", "見出し 5", "Heading 5"}},
    {{"标题 6", "標題 6", "見出し 6", "Heading 6"}},
    {{"引用", "引用", "引用", "Quote"}},
    {{"无序列表", "項目符號列表", "箇条書き", "Bulleted List"}},
    {{"有序列表", "編號列表", "番号付きリスト", "Numbered List"}},
    {{"任务列表", "待辦事項列表", "タスクリスト", "Task List"}},
    {{"代码块", "程式碼區塊", "コードブロック", "Code Block"}},
    {{"表格", "表格", "表", "Table"}},
    {{"表格…", "表格…", "表…", "Table…"}},
    {{"分隔线", "分隔線", "区切り線", "Horizontal Rule"}},
    {{"目录 [TOC]", "目錄 [TOC]", "目次 [TOC]", "Table of Contents [TOC]"}},
    {{"增加缩进", "增加縮排", "インデントを増やす", "Increase Indent"}},
    {{"减少缩进", "減少縮排", "インデントを減らす", "Decrease Indent"}},
    /* placeholders inserted into the document */
    {{"粗体文本", "粗體文字", "ボールドテキスト", "bold text"}},
    {{"斜体文本", "斜體文字", "イタリックテキスト", "italic text"}},
    {{"删除线文本", "刪除線文字", "取り消し線テキスト", "strikethrough text"}},
    {{"高亮文本", "螢光標示文字", "ハイライトテキスト", "highlighted text"}},
    {{"链接文本", "連結文字", "リンクテキスト", "link text"}},
    {{"[链接文本](", "[連結文字](", "[リンクテキスト](", "[link text]("}},
    {{"| 列 %ld ", "| 欄 %ld ", "| 列 %ld ", "| Column %ld "}},
    /* view menu and toolbar */
    {{"显示", "顯示方式", "表示", "View"}},
    {{"视图", "檢視", "表示モード", "View Mode"}},
    {{"仅编辑器", "僅編輯器", "エディタのみ", "Editor Only"}},
    {{"分栏", "分欄", "分割表示", "Split View"}},
    {{"仅预览（阅读模式）", "僅預覽（閱讀模式）", "プレビューのみ（閲覧モード）", "Preview Only (Reading Mode)"}},
    {{"编辑器", "編輯器", "エディタ", "Editor"}},
    {{"预览", "預覽", "プレビュー", "Preview"}},
    {{"显示侧边栏", "顯示側邊欄", "サイドバーを表示", "Show Sidebar"}},
    {{"显示/隐藏侧边栏", "顯示／隱藏側邊欄", "サイドバーを表示／非表示", "Show/Hide Sidebar"}},
    {{"插入图片", "插入影像", "イメージを挿入", "Insert Image"}},
    {{"插入表格…", "插入表格…", "表を挿入…", "Insert Table…"}},
    {{"快捷键", "快速鍵", "ショートカット", "Shortcuts"}},
    {{"搜索命令", "搜尋指令", "コマンドを検索", "Search Commands"}},
    {{"未设置", "未設定", "なし", "None"}},
    {{"请按下快捷键…", "請按下快速鍵…", "キーを押してください…", "Press Keys…"}},
    {{"点按快捷键后按下新的组合键；按 Delete 清除，按 Esc 取消。", "點一下快速鍵後按下新的組合鍵；按 Delete 清除，按 Esc 取消。",
      "ショートカットをクリックしてから新しいキーを押します。Delete で消去、Esc でキャンセルします。",
      "Click a shortcut, then press the new keys. Delete clears it; Esc cancels."}},
    {{"快捷键需要包含 ⌘ 或 ⌃。", "快速鍵需要包含 ⌘ 或 ⌃。", "ショートカットには ⌘ か ⌃ が必要です。", "A shortcut needs ⌘ or ⌃."}},
    {{"%s 原来属于“%s”，已从那里移除。", "%s 原本屬於「%s」，已從那裡移除。", "%s は“%s”に使われていたため、そちらから外しました。",
      "%s was used by “%s” and has been removed from it."}},
    {{"侧边栏", "側邊欄", "サイドバー", "Sidebar"}},
    {{"同步滚动", "同步捲動", "スクロールを同期", "Sync Scrolling"}},
    {{"放大", "放大", "拡大", "Zoom In"}},
    {{"缩小", "縮小", "縮小", "Zoom Out"}},
    {{"实际大小", "實際大小", "実際のサイズ", "Actual Size"}},
    {{"显示工具栏", "顯示工具列", "ツールバーを表示", "Show Toolbar"}},
    {{"进入全屏幕", "進入全螢幕", "フルスクリーンにする", "Enter Full Screen"}},
    /* window and help menus */
    {{"窗口", "視窗", "ウインドウ", "Window"}},
    {{"最小化", "縮到最小", "しまう", "Minimize"}},
    {{"缩放", "縮放", "拡大／縮小", "Zoom"}},
    {{"前置全部窗口", "將全部視窗移至最前", "すべてを手前に移動", "Bring All to Front"}},
    {{"帮助", "輔助說明", "ヘルプ", "Help"}},
    {{"Markdown 语法示例", "Markdown 語法範例", "Markdown 記法サンプル", "Markdown Syntax Sample"}},
    /* sidebar */
    {{"大纲", "大綱", "アウトライン", "Outline"}},
    {{"全部折叠", "全部收合", "すべて折りたたむ", "Collapse All"}},
    {{"新建 Markdown 文件", "新增 Markdown 檔案", "新規 Markdown ファイル", "New Markdown File"}},
    {{"新建 Markdown 文件…", "新增 Markdown 檔案…", "新規 Markdown ファイル…", "New Markdown File…"}},
    {{"新建文件夹", "新增檔案夾", "新規フォルダ", "New Folder"}},
    {{"新建文件夹…", "新增檔案夾…", "新規フォルダ…", "New Folder…"}},
    {{"重命名", "重新命名", "名前を変更", "Rename"}},
    {{"重命名…", "重新命名…", "名前を変更…", "Rename…"}},
    {{"在访达中显示", "在 Finder 中顯示", "Finder に表示", "Show in Finder"}},
    {{"移到废纸篓", "丟到垃圾桶", "ゴミ箱に入れる", "Move to Trash"}},
    {{"打开", "打開", "開く", "Open"}},
    {{"创建", "建立", "作成", "Create"}},
    {{"位置：%s", "位置：%s", "場所：%s", "Location: %s"}},
    {{"将“%s”重命名为：", "將「%s」重新命名為：", "“%s”の新しい名前：", "Rename “%s” to:"}},
    {{"要将“%s”移到废纸篓吗？", "要將「%s」丟到垃圾桶嗎？", "“%s”をゴミ箱に入れますか？", "Move “%s” to the Trash?"}},
    {{"之后可以在废纸篓中找回。", "之後可以在垃圾桶中找回。", "あとでゴミ箱から戻せます。", "You can restore it from the Trash later."}},
    {{"已存在同名文件。", "已存在同名檔案。", "同じ名前のファイルがすでにあります。", "A file with that name already exists."}},
    {{"已存在同名文件夹。", "已存在同名檔案夾。", "同じ名前のフォルダがすでにあります。", "A folder with that name already exists."}},
    {{"已存在同名项目。", "已存在同名項目。", "同じ名前の項目がすでにあります。", "An item with that name already exists."}},
    {{"无法创建文件。", "無法建立檔案。", "ファイルを作成できませんでした。", "Couldn’t create the file."}},
    {{"无法创建文件夹。", "無法建立檔案夾。", "フォルダを作成できませんでした。", "Couldn’t create the folder."}},
    {{"无法重命名。", "無法重新命名。", "名前を変更できませんでした。", "Couldn’t rename it."}},
    {{"无法移到废纸篓。", "無法丟到垃圾桶。", "ゴミ箱に入れられませんでした。", "Couldn’t move it to the Trash."}},
    {{"文件已不存在。", "檔案已不存在。", "ファイルはもう存在しません。", "The file no longer exists."}},
    {{"选择包含 Markdown 文档的文件夹", "選擇包含 Markdown 文件的檔案夾", "Markdown 書類が入ったフォルダを選択", "Choose a folder that contains Markdown documents"}},
    /* documents and alerts */
    {{"未命名", "未命名", "名称未設定", "Untitled"}},
    {{"好", "好", "OK", "OK"}},
    {{"取消", "取消", "キャンセル", "Cancel"}},
    {{"存储", "儲存", "保存", "Save"}},
    {{"不存储", "不儲存", "保存しない", "Don’t Save"}},
    {{"复原", "回復", "復帰", "Revert"}},
    {{"是否要存储对“%s”所做的更改？", "是否要儲存對「%s」所做的變更？", "“%s”に加えた変更を保存しますか？", "Do you want to save the changes made to “%s”?"}},
    {{"如果不存储，你的更改将会丢失。", "如果不儲存，你的變更將會遺失。", "保存しないと、変更内容は失われます。", "Your changes will be lost if you don’t save them."}},
    {{"要复原到上次存储的版本吗？", "要回復到上次儲存的版本嗎？", "最後に保存した状態に戻しますか？", "Revert to the last saved version?"}},
    {{"当前的更改将会丢失。", "目前的變更將會遺失。", "現在の変更内容は失われます。", "Your current changes will be lost."}},
    {{"无法存储文稿。", "無法儲存文件。", "書類を保存できませんでした。", "Couldn’t save the document."}},
    {{"无法打开“%s”。", "無法打開「%s」。", "“%s”を開けませんでした。", "Couldn’t open “%s”."}},
    {{"找不到文件“%s”。", "找不到檔案「%s」。", "ファイル“%s”が見つかりません。", "The file “%s” couldn’t be found."}},
    {{"导出失败。", "輸出失敗。", "書き出せませんでした。", "Export failed."}},
    {{"无法写入文件。", "無法寫入檔案。", "ファイルに書き込めませんでした。", "Couldn’t write the file."}},
    {{"请先存储文稿。", "請先儲存文件。", "先に書類を保存してください。", "Save the document first."}},
    {{"粘贴的图片会保存在文稿所在文件夹的 assets 目录中。", "貼上的影像會儲存在文件所在檔案夾的 assets 目錄中。",
      "ペーストしたイメージは、書類と同じフォルダの assets フォルダに保存されます。", "Pasted images are saved in an “assets” folder next to the document."}},
    {{"无法保存图片。", "無法儲存影像。", "イメージを保存できませんでした。", "Couldn’t save the image."}},
    {{"选择要插入的图片", "選擇要插入的影像", "挿入するイメージを選択", "Choose an image to insert"}},
    {{"插入表格", "插入表格", "表を挿入", "Insert Table"}},
    {{"第一行为表头，不计入行数。", "第一列為表頭，不計入列數。", "1 行目は見出し行で、行数には含まれません。", "The first row is the header and isn’t counted."}},
    {{"插入", "插入", "挿入", "Insert"}},
    {{"列数", "欄數", "列数", "Columns"}},
    {{"行数", "列數", "行数", "Rows"}},
    /* status bar */
    {{"第 %ld 行，第 %ld 列      字数 %s      字符 %s      共 %ld 行", "第 %ld 行，第 %ld 欄      字數 %s      字元 %s      共 %ld 行",
      "%ld 行目、%ld 文字目      単語 %s      文字 %s      全 %ld 行", "Line %ld, Column %ld      Words %s      Characters %s      %ld Lines"}},
    {{"      已选 %lu 个字符", "      已選取 %lu 個字元", "      %lu 文字を選択中", "      %lu Selected"}},
    /* preferences */
    {{"首选项", "偏好設定", "環境設定", "Preferences"}},
    {{"文字", "文字", "テキスト", "Text"}},
    {{"外观", "外觀", "外観", "Appearance"}},
    {{"语言", "語言", "言語", "Language"}},
    {{"字体", "字體", "フォント", "Font"}},
    {{"字号", "字級", "サイズ", "Size"}},
    {{"颜色", "顏色", "カラー", "Color"}},
    {{"文字颜色", "文字顏色", "文字色", "Text Color"}},
    {{"文字颜色…", "文字顏色…", "文字色…", "Text Color…"}},
    {{"浅色模式文字颜色", "淺色模式文字顏色", "ライトモードの文字色", "Light Mode Text Color"}},
    {{"深色模式文字颜色", "深色模式文字顏色", "ダークモードの文字色", "Dark Mode Text Color"}},
    {{"预览正文", "預覽內文", "プレビュー本文", "Preview Text"}},
    {{"默认（系统字体）", "預設（系統字體）", "デフォルト（システムフォント）", "Default (System Font)"}},
    {{"默认（系统等宽字体）", "預設（系統等寬字體）", "デフォルト（等幅フォント）", "Default (System Monospaced)"}},
    {{"默认（与正文相同）", "預設（與內文相同）", "デフォルト（本文と同じ）", "Default (Same as Text)"}},
    {{"等宽字体", "等寬字體", "等幅フォント", "Monospaced"}},
    {{"其他字体", "其他字體", "その他のフォント", "Other Fonts"}},
    {{"使用默认颜色", "使用預設顏色", "デフォルトの色に戻す", "Use Default Color"}},
    {{"代码块的字体和颜色在编辑器和预览中都会使用；标题的字体和大小用于预览，颜色也用于编辑器。",
      "程式碼區塊的字體和顏色在編輯器和預覽中都會使用；標題的字體和大小用於預覽，顏色也用於編輯器。",
      "コードブロックのフォントとカラーはエディタとプレビューの両方で使われます。見出しのフォントとサイズはプレビュー用で、カラーはエディタにも使われます。",
      "Code block font and color apply to both the editor and the preview. Heading font and size apply to the preview; heading color applies to both."}},
    {{"恢复默认", "回復預設值", "デフォルトに戻す", "Restore Defaults"}},
    {{"主题", "主題", "テーマ", "Theme"}},
    {{"跟随系统", "跟隨系統", "システムに合わせる", "System"}},
    {{"浅色", "淺色", "ライト", "Light"}},
    {{"深色", "深色", "ダーク", "Dark"}},
    {{"背景透明度", "背景透明度", "背景の透明度", "Background Transparency"}},
    {{"提高透明度后，可以透过窗口背景看到桌面。", "提高透明度後，可以透過視窗背景看到桌面。", "透明度を上げると、ウインドウの背景越しにデスクトップが見えます。",
      "Increase transparency to see the desktop through the window background."}},
    {{"背景颜色", "背景顏色", "背景色", "Background Color"}},
    {{"强调色", "強調色", "アクセントカラー", "Accent Color"}},
    {{"强调色用于链接、编辑器中的标题和侧边栏的当前项。", "強調色用於連結、編輯器中的標題和側邊欄的目前項目。",
      "アクセントカラーはリンク、エディタの見出し、サイドバーの現在の項目に使われます。",
      "The accent color is used for links, headings in the editor and the current item in the sidebar."}},
    {{"跟随系统（%s）", "跟隨系統（%s）", "システムに合わせる（%s）", "System (%s)"}},
    {{"更改后立即生效。文件对话框等由系统提供的文字会在下次打开 App 时切换。", "變更後立即生效。檔案對話框等由系統提供的文字會在下次打開 App 時切換。",
      "変更はすぐに反映されます。ファイルダイアログなどシステムが表示する文字は、次回 App を開いたときに切り替わります。",
      "Changes apply right away. Text provided by macOS, such as file dialogs, switches the next time you open the app."}},
    /* iPad */
    {{"没有标题", "沒有標題", "見出しがありません", "No Headings"}},
    {{"显示大纲", "顯示大綱", "アウトラインを表示", "Show Outline"}},
    {{"隐藏大纲", "隱藏大綱", "アウトラインを非表示", "Hide Outline"}},
    {{"完成", "完成", "完了", "Done"}},
    {{"更多操作", "更多操作", "その他の操作", "More Actions"}},
    {{"悬浮按钮不透明度", "懸浮按鈕不透明度", "フローティングボタンの不透明度", "Floating Button Opacity"}},
    {{"悬浮按钮在惯用手一侧，大纲在对侧。", "懸浮按鈕在慣用手一側，大綱在對側。", "フローティングボタンは利き手側に、アウトラインは反対側に表示されます。",
      "The floating buttons appear on your dominant-hand side and the outline appears on the opposite side."}},
    {{"默认", "預設", "デフォルト", "Default"}},
    {{"系统提供的文字（如文稿浏览器）跟随 iPad“设置”中本 App 的语言。", "系統提供的文字（如文件瀏覽器）跟隨 iPad「設定」中本 App 的語言。",
      "システムが表示するテキスト（書類ブラウザなど）は、iPad の“設定”でこの App に指定した言語に従います。",
      "Text provided by iPadOS, such as the document browser, follows this app’s language in iPad Settings."}},
    /* Handoff from the Mac */
    {{"连续互通", "接續互通", "Handoff", "Handoff"}},
    {{"iCloud 云盘", "iCloud 雲碟", "iCloud Drive", "iCloud Drive"}},
    {{"添加文件夹…", "加入檔案夾⋯", "フォルダを追加…", "Add Folder…"}},
    {{"选择文件夹…", "選擇檔案夾⋯", "フォルダを選択…", "Choose Folder…"}},
    {{"接力打开文件", "接力打開檔案", "Handoff でファイルを開く", "Open File from Handoff"}},
    {{"要打开 Mac 上的“%@”，需要允许访问它所在的 iCloud 云盘文件夹。请在接下来的窗口中选择“iCloud 云盘”本身（之后所有文件都能直接接力），或包含这个文件的文件夹。",
      "要打開 Mac 上的「%@」，需要允許取用它所在的 iCloud 雲碟檔案夾。請在接下來的視窗中選擇「iCloud 雲碟」本身（之後所有檔案都能直接接力），或包含這個檔案的檔案夾。",
      "Mac の“%@”を開くには、そのファイルがある iCloud Drive のフォルダへのアクセスを許可してください。次の画面で“iCloud Drive”自体（以後すべてのファイルを直接 Handoff できます）か、このファイルを含むフォルダを選択してください。",
      "To open “%@” from your Mac, allow access to its folder in iCloud Drive. In the next window, choose iCloud Drive itself (every file can then be handed off directly) or a folder that contains this file."}},
    {{"所选文件夹不在 iCloud 云盘中。", "所選檔案夾不在 iCloud 雲碟中。", "選択したフォルダは iCloud Drive にありません。", "The folder you chose is not in iCloud Drive."}},
    {{"所选文件夹中没有“%@”。", "所選檔案夾中沒有「%@」。", "選択したフォルダに“%@”はありません。", "“%@” is not in the folder you chose."}},
    {{"无法打开“%@”：文件不存在，或无法从 iCloud 下载。", "無法打開「%@」：檔案不存在，或無法從 iCloud 下載。",
      "“%@”を開けません。ファイルが存在しないか、iCloud からダウンロードできません。", "Can’t open “%@”: the file doesn’t exist or can’t be downloaded from iCloud."}},
    {{"在 Mac 版中打开 iCloud 云盘里的文件时，iPad 的程序坞会出现接力图标，点它即可在这里打开同一文件并停在同一位置。iPad 只能打开你授权过的文件夹中的文件；授权“iCloud 云盘”本身即可覆盖其中所有文件，向左轻扫可移除。两台设备需登录同一 Apple ID，并在设置中开启“接力”。",
      "在 Mac 版中打開 iCloud 雲碟裡的檔案時，iPad 的 Dock 會出現接力圖像，點它即可在這裡打開同一檔案並停在同一位置。iPad 只能打開你授權過的檔案夾中的檔案；授權「iCloud 雲碟」本身即可涵蓋其中所有檔案，向左滑動可移除。兩台裝置需登入同一 Apple ID，並在設定中開啟「接力」。",
      "Mac 版で iCloud Drive のファイルを開くと、iPad の Dock に Handoff アイコンが表示されます。タップすると同じファイルを同じ位置で開きます。iPad では許可したフォルダ内のファイルだけを開けます。“iCloud Drive”自体を許可すれば中のすべてのファイルが対象になります（左にスワイプで削除）。両方のデバイスで同じ Apple ID にサインインし、設定で Handoff をオンにしてください。",
      "When the Mac app shows a file in iCloud Drive, a Handoff icon appears in the iPad’s Dock; tap it to open the same file here at the same place. The iPad can only open files in folders you have allowed; allowing iCloud Drive itself covers every file in it (swipe left to remove). Both devices must be signed in to the same Apple ID with Handoff turned on in Settings."}},
    {{"要打开链接的“%@”，需要允许访问它所在的 iCloud 云盘文件夹。请在接下来的窗口中选择“iCloud 云盘”本身，或包含这个文件的文件夹。",
      "要打開連結的「%@」，需要允許取用它所在的 iCloud 雲碟檔案夾。請在接下來的視窗中選擇「iCloud 雲碟」本身，或包含這個檔案的檔案夾。",
      "リンク先の“%@”を開くには、そのファイルがある iCloud Drive のフォルダへのアクセスを許可してください。次の画面で“iCloud Drive”自体か、このファイルを含むフォルダを選択してください。",
      "To open the linked “%@”, allow access to its folder in iCloud Drive. In the next window, choose iCloud Drive itself or a folder that contains this file."}},
    /* Apple Pencil (Preferences) */
    {{"捏合笔身打开格式菜单", "捏合筆身打開格式選單", "スクイーズでフォーマットメニューを開く", "Squeeze to Open Format Menu"}},
    {{"转动滚动速度", "轉動捲動速度", "回転スクロールの速さ", "Roll Scroll Speed"}},
    {{"消抖", "防抖", "ブレ補正", "Smoothing"}},
    {{"关", "關", "オフ", "Off"}},
    {{"弱", "弱", "弱", "Low"}},
    {{"中", "中", "中", "Medium"}},
    {{"强", "強", "強", "High"}},
    {{"反转滚动方向", "反轉捲動方向", "スクロール方向を反転", "Reverse Scroll Direction"}},
    {{"惯用手", "慣用手", "利き手", "Handedness"}},
    {{"转动时震动反馈", "轉動時震動回饋", "回転時の触覚フィードバック", "Haptic Feedback While Rolling"}},
    {{"自动", "自動", "自動", "Automatic"}},
    {{"右手", "右手", "右手", "Right"}},
    {{"左手", "左手", "左手", "Left"}},
    {{"需要 Apple Pencil Pro。菜单出现在笔尖上方、握笔手的另一侧（右手在左上方，左手在右上方）；“自动”按笔身倾斜的方向判断。菜单打开时转动笔身可滚动笔下的内容，每滚动一段距离笔身震动一下；消抖越强，越不受手的轻微晃动影响，但跟手会稍慢。",
      "需要 Apple Pencil Pro。選單出現在筆尖上方、握筆手的另一側（右手在左上方，左手在右上方）；「自動」依筆身傾斜的方向判斷。選單打開時轉動筆身可捲動筆下的內容，每捲動一段距離筆身震動一下；防抖越強，越不受手的輕微晃動影響，但跟手會稍慢。",
      "Apple Pencil Pro が必要です。メニューはペン先の上、ペンを持つ手と反対側（右手なら左上、左手なら右上）に表示されます。“自動”ではペンの傾きの向きで判断します。メニューを開いている間、ペンを回転させるとペンの下の内容がスクロールし、一定の距離ごとにペンが振動します。ブレ補正を強くするほど手のわずかな揺れに反応しにくくなりますが、追従は少し遅くなります。",
      "Requires Apple Pencil Pro. The menu opens above the tip, on the side away from your hand (upper left for the right hand, upper right for the left); Automatic tells the hand from the way the pencil leans. While the menu is open, rolling the pencil scrolls what is under it, with a haptic tick every so often. Stronger smoothing ignores more hand wobble but follows a little more slowly."}},
    /* Windows */
    {{"需要 %s 才能显示预览。", "需要 %s 才能顯示預覽。", "プレビューを表示するには %s が必要です。", "%s is needed to show the preview."}},
    {{"编辑器仍可使用。可以从微软网站免费下载 WebView2 运行时。", "編輯器仍可使用。可以從微軟網站免費下載 WebView2 執行階段。",
      "エディタは引き続き使用できます。WebView2 ランタイムは Microsoft の Web サイトから無料でダウンロードできます。",
      "The editor still works. The WebView2 Runtime is a free download from Microsoft."}},
    {{"Markdown 文件", "Markdown 檔案", "Markdown ファイル", "Markdown Files"}},
    {{"HTML 文件", "HTML 檔案", "HTML ファイル", "HTML Files"}},
    {{"PDF 文件", "PDF 檔案", "PDF ファイル", "PDF Files"}},
    {{"所有文件", "所有檔案", "すべてのファイル", "All Files"}},
    {{"在资源管理器中显示", "在檔案總管中顯示", "エクスプローラーで表示", "Show in File Explorer"}},
    {{"移到回收站", "移到資源回收筒", "ごみ箱に移動", "Move to Recycle Bin"}},
    {{"要将“%s”移到回收站吗？", "要將「%s」移到資源回收筒嗎？", "“%s”をごみ箱に移動しますか？", "Move “%s” to the Recycle Bin?"}},
    {{"之后可以在回收站中找回。", "之後可以在資源回收筒中找回。", "あとでごみ箱から元に戻せます。", "You can restore it from the Recycle Bin later."}},
    {{"无法移到回收站。", "無法移到資源回收筒。", "ごみ箱に移動できませんでした。", "Couldn’t move it to the Recycle Bin."}},
    /* Page zoom */
    {{"文字大小", "文字大小", "文字サイズ", "Text Size"}},
    {{"页面缩放", "頁面縮放", "ページの拡大／縮小", "Page Zoom"}},
    {{"放大页面", "放大頁面", "ページを拡大", "Zoom Page In"}},
    {{"缩小页面", "縮小頁面", "ページを縮小", "Zoom Page Out"}},
    {{"重置页面缩放", "重設頁面縮放", "ページの倍率をリセット", "Reset Page Zoom"}},
    {{"自定义…", "自訂…", "カスタム…", "Custom…"}},
    {{"输入 25 到 500 之间的百分比。", "輸入 25 到 500 之間的百分比。", "25 から 500 までのパーセントを入力してください。", "Enter a percentage from 25 to 500."}},
};

enum { NTABLE = (int)(sizeof TABLE / sizeof *TABLE) };

static int g_lang = LANG_HANS;

/* open-addressing hash of the keys */
enum { HSIZE = 1024 };
static short g_hash[HSIZE];
static int g_hash_ready;

static unsigned hash_str(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static void build_hash(void) {
    for (int i = 0; i < HSIZE; i++) g_hash[i] = -1;
    for (int i = 0; i < NTABLE; i++) {
        unsigned h = hash_str(TABLE[i].s[0]) & (HSIZE - 1);
        while (g_hash[h] >= 0) h = (h + 1) & (HSIZE - 1);
        g_hash[h] = (short)i;
    }
    g_hash_ready = 1;
}

static int find(const char *zh) {
    if (!g_hash_ready) build_hash();
    for (unsigned h = hash_str(zh) & (HSIZE - 1); g_hash[h] >= 0; h = (h + 1) & (HSIZE - 1))
        if (!strcmp(TABLE[g_hash[h]].s[0], zh)) return g_hash[h];
    return -1;
}

void i18n_set(int lang) { g_lang = lang >= 0 && lang < LANG_COUNT ? lang : LANG_EN; }
int i18n_lang(void) { return g_lang; }

const char *T(const char *zh) {
    if (!zh || g_lang == LANG_HANS) return zh;
    int i = find(zh);
    return i >= 0 ? TABLE[i].s[g_lang] : zh;
}

int i18n_has(const char *zh) { return find(zh) >= 0; }

const char *i18n_key(const char *s, int lang) {
    if (!s || lang < 0 || lang >= LANG_COUNT) return NULL;
    for (int i = 0; i < NTABLE; i++)
        if (!strcmp(TABLE[i].s[lang], s)) return TABLE[i].s[0];
    return NULL;
}

int i18n_lang_for_code(const char *code) {
    if (!code) return LANG_EN;
    if (!strncasecmp(code, "zh", 2)) {
        /* Traditional: zh-Hant, or a region that writes it (Taiwan, Hong Kong, Macau) */
        if (strstr(code, "Hant") || strstr(code, "-TW") || strstr(code, "-HK") || strstr(code, "-MO") || strstr(code, "_TW") ||
            strstr(code, "_HK"))
            return strstr(code, "Hans") ? LANG_HANS : LANG_HANT;
        return LANG_HANS;
    }
    if (!strncasecmp(code, "ja", 2)) return LANG_JA;
    return LANG_EN;
}

const char *i18n_code(int lang) {
    static const char *const codes[LANG_COUNT] = {"zh-Hans", "zh-Hant", "ja", "en"};
    return lang >= 0 && lang < LANG_COUNT ? codes[lang] : "en";
}

const char *i18n_native_name(int lang) {
    static const char *const names[LANG_COUNT] = {"简体中文", "繁體中文", "日本語", "English"};
    return lang >= 0 && lang < LANG_COUNT ? names[lang] : "English";
}

/* printf and Foundation conversions, e.g. "%ld%s" or "%@" */
static void conversions(const char *s, char *out, size_t n) {
    size_t o = 0;
    for (; *s && o + 1 < n; s++) {
        if (*s != '%') continue;
        s++;
        if (*s == '%') continue;
        out[o++] = '%';
        while (*s && !strchr("diouxXeEfgGcsp@", *s) && o + 1 < n) out[o++] = *s++;
        if (*s && o + 1 < n) out[o++] = *s;
        if (!*s) break;
    }
    out[o] = 0;
}

int i18n_check(char *err, size_t n) {
    int bad = 0;
    if (n) err[0] = 0;
#define FAIL(...)                                    \
    do {                                             \
        if (!bad++ && n) snprintf(err, n, __VA_ARGS__); \
    } while (0)
    for (int i = 0; i < NTABLE; i++) {
        char want[64], got[64];
        conversions(TABLE[i].s[0], want, sizeof want);
        for (int l = 0; l < LANG_COUNT; l++) {
            if (!TABLE[i].s[l] || !TABLE[i].s[l][0]) FAIL("missing %s for \"%s\"", i18n_code(l), TABLE[i].s[0]);
            else {
                conversions(TABLE[i].s[l], got, sizeof got);
                if (strcmp(want, got)) FAIL("%s of \"%s\" has conversions \"%s\", want \"%s\"", i18n_code(l), TABLE[i].s[0], got, want);
            }
        }
        for (int j = 0; j < i; j++)
            for (int l = 0; l < LANG_COUNT; l++)
                if (!strcmp(TABLE[i].s[l], TABLE[j].s[l]))
                    FAIL("\"%s\" and \"%s\" are both \"%s\" in %s", TABLE[j].s[0], TABLE[i].s[0], TABLE[i].s[l], i18n_code(l));
    }
#undef FAIL
    return bad;
}
