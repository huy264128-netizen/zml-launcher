# ZML 主题包 v2

在窗口右上角点换肤图标，或进入「设置 → 常规 → 主题中心…」。首次设置可以先展开「运行方式、语言与主题（可选）」。两个入口会切换到同一个独立页面[主题中心](THEME-CENTER.md)。

1. 选择「导入主题…」，打开可信的本地 ZIP 或 QSS。导入完成会在库中选中新条目，主窗口仍保持原样。
2. 用鼠标或上下方向键选择卡片。试用预览里的首页、助手和设置，所有内容均为本地示例。
3. 「应用主题」会保存选择并立即切换整个界面，继续留在主题中心方便比较。按 Esc 或点「返回」会放弃预览并回到上一页。已经导入的文件保留。暂时切到其他标签再回来可以继续预览。
4. 「恢复默认」会立即保存并切回系统配色。只想查看默认外观时，先选列表第一张卡片。

若主题妨碍操作，使用 `zml --no-theme` 启动。本次会话跳过已保存的主题，打开主题中心后点「恢复默认」即可清除保存的选择。主题缺失或无效时也会临时使用默认外观，启动器不会在启动过程中改写主题配置。

## 九款预设

以下九款完整配色随启动器编译，无需导入或联网。默认主题保留 ZML 样式并跟随系统明暗配色。「系统原生」关闭全部 QSS，由启动器直接提供，无需主题包。各款名称链接到可直接修改的源文件，另附相同内容的独立导入包。

| 名称与源文件 | 稳定 ID | 导入包 |
| --- | --- | --- |
| [极简云白 · Cloud White](../../assets/themes/zml.cloud-white/) | `zml.cloud-white` | [三件套 ZIP](zml.cloud-white.zip) |
| [暖纸杏 · Apricot Paper](../../assets/themes/zml.apricot-paper/) | `zml.apricot-paper` | [三件套 ZIP](zml.apricot-paper.zip) |
| [柔和薄荷 · Material Mint](../../assets/themes/zml.material-mint/) | `zml.material-mint` | [三件套 ZIP](zml.material-mint.zip) |
| [午夜 OLED · Midnight OLED](../../assets/themes/zml.midnight-oled/) | `zml.midnight-oled` | [三件套 ZIP](zml.midnight-oled.zip) |
| [北极霜夜 · Arctic Frost](../../assets/themes/zml.arctic-frost/) | `zml.arctic-frost` | [三件套 ZIP](zml.arctic-frost.zip) |
| [霓虹赛博 · Neon Cyber](../../assets/themes/zml.neon-cyber/) | `zml.neon-cyber` | [三件套 ZIP](zml.neon-cyber.zip) |
| [草坡方块 · Meadow Blocks](../../assets/themes/zml.meadow-blocks/) | `zml.meadow-blocks` | [三件套 ZIP](zml.meadow-blocks.zip) |
| [琥珀终端 · Amber Terminal](../../assets/themes/zml.amber-terminal/) | `zml.amber-terminal` | [三件套 ZIP](zml.amber-terminal.zip) |
| [樱花手帖 · Sakura Notes](../../assets/themes/zml.sakura-notes/) | `zml.sakura-notes` | [三件套 ZIP](zml.sakura-notes.zip) |

## 制作一个包

第一次制作主题，可以跟着[主题设计教程](THEME-DESIGN.md)把「极简云白」改成「藤紫」，对照预览图和成品 ZIP 检查效果。

ZIP 根目录恰好包含以下三个普通文件。文件名区分大小写。不要把外层文件夹、空目录、系统生成的隐藏文件或其他资源打进包里。

```text
example.zip
├── theme.qss
├── logo.png
└── theme.json
```

### theme.json

使用 UTF-8 编码，文件上限 16 KiB。完整示例见[极简云白的 theme.json](../../assets/themes/zml.cloud-white/theme.json)。可以用下面的脚本在仓库根目录创建一套可编辑的三件套，继承完整配色，并换成你自己的 ID、文案、配色、图标和样式。

```python
import json
from pathlib import Path
from shutil import copyfile

source = Path("assets/themes/zml.cloud-white")
example = Path("example")
example.mkdir()
data = json.loads((source / "theme.json").read_text(encoding="utf-8"))
data.update(formatVersion=2, id="studio.cool-paper", name="Cool Paper",
            nameZh="清纸", description="Paper tones and cool blue accents.",
            descriptionZh="淡色纸面配冷蓝强调色。", author="Example Studio", version="1.0.0")
data["colors"]["canvas"] = "#F0F5FA"
(example / "theme.json").write_text(
    json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
copyfile(source / "theme.qss", example / "theme.qss")
copyfile(source / "logo.png", example / "logo.png")
```

| 字段 | 要求 | 含义 |
| --- | --- | --- |
| `formatVersion` | 必填，数字 `2` | 完整配色包。旧版 `1` 仍可导入 |
| `id` | 必填，最多 96 个 ASCII 字符 | 稳定标识，例如 `studio.mint-light`。用小写字母与数字组成各段，段间用单个点或连字符，不能使用系统保留文件名。不要随翻译、版本或 ZIP 文件名变化 |
| `name` | 必填，1–96 个字符 | 英文或通用名称 |
| `description` | 必填，1–512 个字符 | 一句简短介绍 |
| `version` | 必填，1–64 个字符的字符串 | 主题自身的版本，建议使用 `1.0.0` |
| `nameZh`、`descriptionZh` | 可选，分别同名称和简介上限 | 中文界面优先使用，缺少时逐字段回退 |
| `author` | 可选，最多 128 个字符 | 主题作者或团队 |
| `colors` | v2 必填 | 包含数字 `version` 与完整颜色清单 |
| `iconStyle` | 可选，放在清单顶层 | 提供完整配色的主题可用 `angular` 选择折角图标。默认使用 `rounded` 圆角图标，缺省和未识别值也使用圆角 |

文字字段按 Qt 字符串长度计，空白会合并。顶层未知扩展字段忽略。中文与英文跟随本次启动已生效的界面语言，修改语言偏好后需重启。元数据只用作展示，不执行脚本或加载链接。

### colors.version = 1

完整主题为下表每个角色提供一个不透明的六位 `#RRGGBB` 字符串，大小写均可。包括 `version` 在内共 114 个键。角色名区分大小写。缺少任一项、类型或色值错误、未知角色和不支持的版本都会阻止导入或应用。清单与 C++ 字段在 [ThemeColors.hpp](../../include/Gui/ThemeColors.hpp) 中对应。

| 用途 | 必填键 |
| --- | --- |
| 界面与文字 | `canvas`、`surface`、`input`、`ink`、`secondary`、`disabledInk`、`placeholder`、`line`、`lineStrong`、`subtle`、`subtleHover`、`subtlePressed` |
| 交互与选中 | `accent`、`accentHover`、`accentPressed`、`onAccent`、`accentText`、`tint`、`tintStrong`、`focus`、`selection`、`selectionText`、`highlight`、`highlightedText` |
| 按钮与图标 | `button`、`buttonHover`、`buttonPressed`、`buttonChecked`、`buttonDisabled`、`buttonText`、`icon`、`iconSelected`、`iconDisabled`、`switchOff`、`switchThumb` |
| 状态 | `success`、`successTint`、`successText`、`warning`、`warningTint`、`warningText`、`danger`、`dangerHover`、`dangerPressed`、`onDanger`、`dangerTint`、`dangerText` |
| 进度与滚动 | `progressTrack`、`progressFill`、`progressText`、`progressBar`、`scrollHandle`、`scrollHover`、`scrollPressed` |
| 弹出界面 | `menu`、`menuText`、`menuSelection`、`menuSelectionText`、`tooltip`、`tooltipText` |
| Qt 调色板 | `light`、`midlight`、`dark`、`mid`、`shadow`、`brightText`、`link`、`linkVisited`、`alternateBase` |
| 聊天、实例和下载 | `chatAssistant`、`chatUser`、`chatNotice`、`chatSpeaker`、`composer`、`instanceCard`、`instanceHover`、`instanceSelected`、`downloadCard`、`downloadStatus`、`downloadStatusText`、`badge`、`badgeText` |
| 运行监控 | `graphBorder`、`graphGrid`、`graphAxis`、`graphLabel`、`graphCommitted`、`graphCrosshair`、`graphUsed` |
| 日志 | `logTrace`、`logDebug`、`logInfo`、`logWarn`、`logError`、`logFatal`、`logMatch`、`logMatchText` |
| 终端标准色 | `ansiBlack`、`ansiRed`、`ansiGreen`、`ansiYellow`、`ansiBlue`、`ansiMagenta`、`ansiCyan`、`ansiWhite`、`ansiBrightBlack`、`ansiBrightRed`、`ansiBrightGreen`、`ansiBrightYellow`、`ansiBrightBlue`、`ansiBrightMagenta`、`ansiBrightCyan`、`ansiBrightWhite` |

- `accent`、`accentHover`、`accentPressed` 上的文字和勾选图标使用 `onAccent`。危险按钮的三种底色都与 `onDanger` 配对。消息徽标使用对应的 `Tint` 背景与 `Text` 前景。
- 列表用 `selection` 与 `selectionText`，输入框选区用 `highlight` 与 `highlightedText`。`progressFill` 会从进度文字下方经过，文字要在填充和轨道上都可读。`progressBar` 用于无字进度条。
- 设置分类和实例图标在普通、选中、禁用时分别使用 `icon`、`iconSelected`、`iconDisabled`。文件夹和排序箭头也用 `iconSelected` 作强调色。请在输入框、按钮、选中行和禁用底色上检查对比度。草坡方块、琥珀终端和霓虹赛博使用折角图标，其他预设使用圆角图标。主题包无需附加图标文件。
- 日志的标准十六色采用 `ansi…` 角色。日志内容明确指定的扩展色与真彩色、游戏资源图片、账号头像和应用品牌保留原值。
- 角色验证检查结构。作者应在真实界面检查颜色对比，建议正文至少达到 4.5∶1，图标和焦点至少达到 3∶1。尤其检查错误提示、选中文字和按钮的悬停、按下、禁用态。

### theme.qss

使用 UTF-8，最多 256 KiB。完整主题可用 `theme(角色名)` 引用清单颜色。渲染前会将引用展开为已验证的六位 RGB，未知角色会报错。建议保持配色集中在清单中，QSS 管理形状、留白、边框和需要单独适配的选择器。

```css
QWidget#launcherBar { background: theme(surface); }
QTabBar::tab:selected { color: theme(accentText); border-bottom-color: theme(focus); }
QFrame#chatUserMessage { background: theme(chatUser); border-radius: 10px; }
```

请让 `QTreeView#instanceTree` 的分支和条目共享整行状态色，保留 Qt 的图标区域。宽侧边框和负内边距会遮住文件夹或实例图标。键盘焦点样式只针对可操作控件，避免用 `QWidget:focus` 影响窗口容器。例行检查还要覆盖已选和未选行、图标、日志、工具状态、滚动条和禁用按钮。

启动器先应用相应调色板和共用控件样式，再追加包内规则。Qt 仍按选择器优先级解释属性。导入检查基本结构和本地图片引用，Qt 最终决定各个声明是否生效。仅导入可信主题。旧 QSS 覆盖仍可按原方式使用颜色字面量。

### logo.png

准备一张有使用权的正方形 PNG，尺寸为 **128 × 128** 或 **256 × 256**，文件最多 2 MiB。推荐留出少许内边距，确保缩到 20 像素时仍可识别。它用于主题卡片与当前主题标识，应用程序图标和品牌保持原样。QSS 可以通过 `url("logo.png")` 引用这张图，新版包不包含其他图片。

在三件套所在目录中执行以下命令，生成一个新 ZIP。请确保目标文件名尚不存在，避免打包工具沿用旧 ZIP 中的其他条目。

```sh
zip -X ../example.zip theme.qss logo.png theme.json
```

## 存储与兼容

| 类型 | `launcher.json` 的 `theme` 值 | 读取位置 |
| --- | --- | --- |
| 默认 | 空字符串 | 启动器原有样式及当前系统调色板 |
| 编译时内置 | `builtin:<id>` | 只读 Qt 资源 `:/themes/<id>/` |
| v1 和 v2 导入 | `package:<id>` | 配置目录的 `themes/.packages/<id>/` |
| 原有 QSS 或旧 ZIP | 原主题目录名 | 配置目录的 `themes/<文件名去掉扩展名>/` |

- 版本化包用清单 ID 定位。重复导入相同 ID 会报错。可另外导入与内置主题同 ID 的副本，两者各有来源标记和独立配置键。更换同一 ID 的版本前，应先恢复默认，退出程序，备份并移走原来对应的已导入目录，再导入新版。内置资源随程序发布，不提供覆盖或删除操作。
- 单个 QSS 仍可直接使用，例如[青竹.qss](青竹.qss)。旧 ZIP 必须在根目录放置 `theme.qss`，可附带 PNG、JPG、JPEG 图片及子目录。旧版重名时仍按原规则追加 ` (2)` 等序号。已有配置、安装目录和旧版配置路径的沿用逻辑保持不变。
- 出现 `theme.json` 即按版本化包处理。旧 v1 只有清单、图片和 QSS，界面标注为“样式覆盖”。若 v1 提供 `colors`，也必须完整通过配色校验。缺少图片、版本不支持或清单不合规都会拒绝导入。版本化包安装后缺失清单也不会按旧版重新解释。
- 所有外部文件都由用户主动选择。主题中心不联网、不上传数据、不自动安装下载目录里的 ZIP。归档文件及解压内容各不超过 8 MiB，最多 128 个普通文件，版本化包还必须恰好有三个条目。图片每张不超过 2 MiB，最多 512 处引用，只能指向主题内的相对路径并使用正斜杠。保留既有链接、重复路径、目录名和文件类型检查。QSS 不允许 `qproperty-`、反斜杠和 `@`。
- 通过检查的内容先写入私有临时目录，校验后再将整个目录改名发布。导入并不写入当前主题偏好。重新加载和正式应用前都会再检查主题内容。
