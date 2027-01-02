# 为 ZML 设计主题

这篇教程把内置的「极简云白」改成「藤紫」。我们让「启动游戏」成为首页最醒目的操作，用浅紫色标出当前实例，让进度条上的数字在填充前后都能看清。准备一个能保存 UTF-8 的文本编辑器和 ZIP 压缩工具就能开始，无需编译 ZML。

| 起点 · [极简云白](zml.cloud-white.zip) | 成品 · [藤紫示例包](examples/example.wisteria.zip) |
| --- | --- |
| ![极简云白预览，蓝色下划线、浅蓝选中行和蓝色启动按钮](examples/cloud-white.png) | ![藤紫预览，浅紫标签、紫色选中行和深紫启动按钮](examples/wisteria.png) |

两张图来自 ZML 的「首页」交互预览。想先试用成品，可以在顶栏点换肤图标，选择「导入主题…」，打开 `example.wisteria.zip`。导入后只切换预览，点「应用主题」才会保存并切换整个窗口。

> **只想改一两处外观？** 可以直接导入单个 UTF-8 `.qss` 文件，参考[青竹.qss](青竹.qss)。它沿用系统明暗配色，适合微调圆角、边框和间距。单文件没有颜色清单，不能用 `theme(...)`。需要统一图标、日志、图表和各页面的配色时，请按下面的步骤制作 v2 主题包。

## 1. 复制一套接近目标的主题

解压上方的「极简云白」，或复制[它的源目录](../../assets/themes/zml.cloud-white/)。如果要做深色主题，可以从[午夜 OLED](zml.midnight-oled.zip)起步，沿用已经适合深底的文字、图标和日志颜色。

| 文件 | 你要做的事 |
| --- | --- |
| `theme.json` | 填写名称、简介和配色。用 UTF-8 保存，最多 16 KiB。 |
| `theme.qss` | 用 Qt 样式表调整具体控件的形状和状态。文件须有有效规则，UTF-8，最多 256 KiB。 |
| `logo.png` | 主题卡片和顶栏使用的标识。用 128 × 128 或 256 × 256 的正方形 PNG，最多 2 MiB。 |

在 `theme.json` 顶层逐项修改以下字段，**保留原有的 `formatVersion` 和整个 `colors` 对象**。中文界面优先显示 `nameZh` 和 `descriptionZh`。

```json
{
  "id": "example.wisteria",
  "name": "Wisteria",
  "nameZh": "藤紫",
  "description": "Violet actions and pale lilac selections on a light canvas.",
  "descriptionZh": "用深紫色标出主要操作，用浅紫色标出选中项。",
  "version": "1.0.0",
  "author": "ZML 主题教程"
}
```

给自己的作品换一个稳定的 `id`，例如 `lin.wisteria`。各段用小写英文字母和数字，段间用单个点或连字符。已导入示例包时也要换 ID 才能并排比较。注意三个版本号的区别。

- `formatVersion` 为数字 `2`，表示主题包格式。
- `colors.version` 为数字 `1`，表示配色字段的版本。
- 顶层 `version` 是作品的版本字符串，由你更新。

## 2. 先分配颜色，再看控件状态

在 `colors` 里按下表修改已有键的值。同一行的键都填同一个色值，其余键沿用「极简云白」。例如把 `"accent": "#215AC4"` 改成 `"accent": "#64419D"`。按键名修改能保留日志、警告和危险操作各自的含义。

| 用途 | 色值 | 要改的键 |
| --- | --- | --- |
| 窗口底色 | `#F8F5FF` | `canvas` |
| 正文和进度数字 | `#302540` | `ink`、`buttonText`、`progressText` |
| 次要信息和普通图标 | `#635675` | `secondary`、`icon`、`placeholder` |
| 细边框 | `#DFD6EE` | `line` |
| 主操作、文字选区、无字进度条 | `#64419D` | `accent`、`highlight`、`progressBar` |
| 主操作悬停 | `#523386` | `accentHover` |
| 主操作按下 | `#41256F` | `accentPressed` |
| 键盘焦点 | `#8151BF` | `focus` |
| 强调文字和选中图标 | `#492776` | `accentText`、`iconSelected`、`selectionText`、`menuSelectionText`、`link`、`chatSpeaker`、`downloadStatusText`、`badgeText` |
| 浅色背景 | `#F0E9FF` | `tint`、`button`、`instanceHover`、`chatUser`、`downloadStatus`、`badge` |
| 悬停加深 | `#E9DFFD` | `tintStrong`、`buttonHover` |
| 选中行和按下的次要按钮 | `#DFCEFA` | `selection`、`instanceSelected`、`menuSelection`、`buttonChecked`、`buttonPressed` |
| 有文字的进度条填充 | `#CEB5F4` | `progressFill` |

**为什么要分开设置？** 预览里的实例列表使用 `selection`，真实首页的实例树使用 `instanceSelected`，两者都搭配 `selectionText`。试着只把 `instanceSelected` 换成浅杏色 `#FFE4C4`，应用后首页的选中行会变色，预览列表仍是浅紫色。在搜索框里拖选文字时，用的则是 `highlight` 和 `highlightedText`。

主按钮在普通、悬停和按下时都用 `onAccent` 显示文字，示例沿用了白色。进度数字则会跨过 `progressTrack` 和 `progressFill` 两种底色。如果直接拿主按钮的深紫色填充进度条，深色数字与填充色的对比度只有 **1.90∶1**。改用浅紫色 `#CEB5F4` 后，对比度提高到 **7.88∶1**。

所有颜色都要写成不透明的 `#RRGGBB`。当前版本要求保留全部 113 个颜色角色，名称区分大小写，不能自行添加或删除。完整列表见[主题包格式](THEME-PACKAGE.md)。

## 3. 用 QSS 调整局部外观

把示例目录中的 `theme.qss` **全文替换**为以下内容。ZML 已经提供共用控件样式，包内规则会追加在后面。这里让顶栏选中项带浅色底和下划线，给下载卡片加一条细边，增大启动按钮的圆角。

```css
QTabBar#launcherTabs::tab:selected {
    background: theme(tint);
    color: theme(accentText);
    border-bottom-color: theme(accent);
}
QTabBar#launcherTabs::tab:selected:hover {
    background: theme(tintStrong);
}
QFrame#downloadTaskCard {
    border-left: 3px solid theme(accent);
    border-radius: 10px;
}
QPushButton#launchGame {
    border-radius: 14px;
}
QPushButton[danger="true"]:enabled:checked:!hover:!pressed {
    background: theme(dangerTint);
    color: theme(dangerText);
}
```

读第一条规则时，`QTabBar` 是控件类型，`#launcherTabs` 指定顶栏，`::tab` 指其中一个标签，`:selected` 限定选中状态。把 `#launcherTabs` 换成 `#homeTabs` 就能单独调整运行管理顶部标签。启动按钮只改圆角，切换到停止模式时仍会使用危险操作配色。

最后一条规则可以在「设置」预览里验证。点「移除示例」后移开鼠标，按钮进入选中状态，文字变成「还原示例」。这时为它同时指定浅红底和深红字，避免白字落在浅底上。`:!hover:!pressed` 让悬停和按下时继续使用原有反馈。

| 省略最后一条规则 | 加上最后一条规则 |
| --- | --- |
| ![还原示例按钮的白字在浅紫底上难以辨认](examples/checked-before.png) | ![还原示例按钮改为浅红底和深红字](examples/checked-after.png) |

| 想改的地方 | 可以从这些选择器开始 |
| --- | --- |
| 实例树选中行 | `QTreeView#instanceTree::branch:selected` 和 `QTreeView#instanceTree::item:selected` 一起设置，避免图标旁边的底色断开 |
| 助手消息与输入区 | `QFrame#chatUserMessage`、`QFrame#chatAssistantMessage`、`QFrame#composer` |
| 警告提示 | `QLabel#toolCallState[tone="warning"]`，同时检查 `warningText` 与 `warningTint` |
| 设置分类和内容区 | `QListView#settingsNavigation`、`QFrame#settingsPanel` |

找其他控件时，可查[共用样式](../../src/Gui/LauncherStyle_p.hpp)或在 `src/Gui/` 搜索 `setObjectName`。外部 QSS 用 `theme(accent)` 引用颜色。源码里的 `@accent@` 是内部写法，导入器会拒绝含 `@`、反斜杠或 `qproperty-` 的规则。

## 4. 打包并试用

示例用[樱花手帖的标识](../../assets/themes/zml.sakura-notes/logo.png)替换了原来的 `logo.png`。发布自己的作品时，换成有权使用的图案，缩到 20 像素检查轮廓是否清楚。想配合方形控件使用折角图标，可在清单顶层添加 `"iconStyle": "angular"`，默认使用圆角图标。

在工作目录里**选中三个文件**，压缩为一个新 ZIP。打开压缩包应直接看到 `theme.json`、`theme.qss` 和 `logo.png`，没有外层文件夹、隐藏文件或其他图片。也可以在这三个文件所在目录运行以下 Python 3 命令，将 ZIP 写到上一级目录。

```sh
python -m zipfile -c ../example.wisteria.zip theme.json theme.qss logo.png
```

从顶栏或「设置 → 常规 → 主题中心…」导入可信的本地 ZIP。先在预览里试下面三项，示例操作不会启动游戏、发出对话请求或改动真实设置。

1. **首页**　搜索实例，用键盘切换选中行，再点「启动游戏」让进度在 65% 和 100% 之间切换。检查数字、选区和焦点框。
2. **助手**　发送一段较长的示例文字，观察两种气泡的边界和文字换行。
3. **设置**　展开下拉框，切换复选框，点「移除示例」再还原，检查警告、成功和危险操作是否容易区分。

点「应用主题」后，再检查真实首页的树形分支、右键菜单、日志搜索高亮和运行监控曲线。试着缩窄窗口、放大系统字体，用 Tab 键走一遍常用操作。建议正文和背景的对比度至少为 4.5∶1，图标、焦点框和相邻底色至少为 3∶1。导入器不会检查对比度，可以参考[预设主题的配色检查](../../tests/theme-entry/audit.py)。

## 常见问题

| 现象 | 处理方法 |
| --- | --- |
| 提示颜色缺失或角色无效 | 对照原清单检查拼写、大小写和六位色值。确认 `theme(...)` 引用的是已有颜色角色。 |
| 导入成功，某条规则没出现 | 检查控件类型、对象名和状态。Qt 会比较选择器优先级。主题中心的操作区保留共用样式，请在预览和实际页面检查外部 QSS。 |
| 改了 ZIP，界面没更新 | 导入会保存一份本地副本。比较不同草稿可用 `lin.wisteria-a` 和 `lin.wisteria-b`。同 ID 不能覆盖，改文件名或 `version` 也无效。正式升级见[存储与兼容](THEME-PACKAGE.md#存储与兼容)。 |
| 主题让界面难以操作 | 用 `zml --no-theme` 启动，进入主题中心点「恢复默认」。这个启动参数只跳过本次加载。 |
