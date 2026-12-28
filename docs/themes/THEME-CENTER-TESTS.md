# 主题中心入口与绘制回归

## 如何复核

优先看同一主题的 `zh_CN/100/dark/home.png`、`tree.png`、`menu.png`、`rows.png`、`center.png` 和 `restored.png`。再与浅色系统、125% 和 200% 的同一页面比较。默认主题独立成包，作为系统配色的对照。应用之前的 `preview.png` 允许目录与预览配色不同。

| 页面 | 观察点 | 测试如何准备 |
| --- | --- | --- |
| 首页 | 根行和子行选中后，装饰区与正文底色连续。未选中实例显示透明图标。焦点只出现在当前控件。 | 在临时目录创建六个只有版本号的实例，用鼠标选中后按向下键，在真实树上打开上下文菜单，关闭菜单而不触发命令。 |
| 启动日志 | 级别、警告、错误、ANSI、占位符和搜索匹配的前景与底色 | 向真实日志控件追加四条本地样本，输入搜索词再清空。 |
| 下载中心 | 筛选、空列表、禁用操作与图标 | 打开实际下载中心，不创建下载任务。 |
| 资源下载 | 目标实例、项目和版本选中行、警告与版本标签 | 在真实列表中填入本地条目。写入时阻断列表信号，不搜索或下载。 |
| 助手 | 空会话、用户和助手消息卡、成功、失败与进行中的工具标记 | 在临时会话库写入一组示例问答，使用会话搜索入口打开。只更新工具状态控件，不调用助手或工具。 |
| 常规设置 | 当前主题名称、入口、导航图标与其他未保存字段 | 从设置打开同一个主题页，按 Esc 返回。设置专项另行核对保存失败和目录草稿。 |
| 主题中心 | 候选与当前状态、按钮前景、悬停、按下、禁用、焦点与滚动条 | 从顶栏进入，选择、应用、返回，缩小窗口后从设置重进，恢复默认后再次应用并跨进程检查。 |

实际页面检查在 [ThemeEntryTest.cpp](../../tests/theme-entry/ThemeEntryTest.cpp) 和 [PagePaintChecks.hpp](../../tests/theme-entry/PagePaintChecks.hpp)。测试会取真实控件绘制图像的像素、调色板、文字格式和焦点状态。首页检查覆盖图标前方、图标下方和行末底色，确认树获得键盘焦点后四条窗口外缘没有主题强调色或焦点色。菜单为单独弹出层，因此单独截取。

[配色检查](../../tests/theme-entry/audit.py) 对照 C++ 角色清单和导入 ZIP，检查预设 QSS 中的配色引用、负内边距与宽装饰边框，并核对常用文字组合至少 4.5∶1、图标和焦点等组合至少 3∶1。静态结果只覆盖脚本列出的组合，仍需查看真实页面。导入、重复 ID、缺失主题、失败回滚以及逐项缺色的用例见 [GeneralSettingsTest.cpp](../../tests/settings-general/GeneralSettingsTest.cpp)。

## 在 Linux 本地复现

在仓库根目录使用已安装的 Qt、CMake、Ninja、编译器和 Python 3。以下命令在新的输出目录单线程构建，保留上一次的证据。普通程序只用于编译和记录指纹。实际入口测试额外链接 Qt Test 回调和测试钥匙串，包含正式 `main()`、主窗口和业务页。测试回调只注册在测试目标中。

```sh
set -eu
out="$(mktemp -d "$PWD/build-theme-XXXXXX")"
export HOME="$out/home"
export XDG_CONFIG_HOME="$HOME/config" XDG_DATA_HOME="$HOME/data"
export XDG_CACHE_HOME="$HOME/cache" XDG_RUNTIME_DIR="$HOME/run"
export DBUS_SESSION_BUS_ADDRESS="unix:path=$HOME/no-session"
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$HOME/no-system"
export QT_STYLE_OVERRIDE=Fusion QT_QPA_PLATFORM=offscreen
export QT_IM_MODULE=compose QT_IM_MODULES=compose QT_QPA_PLATFORMTHEME=
export ZML_GOOGLE_OAUTH_JSON=
mkdir -p "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"
mkdir -m 700 "$XDG_RUNTIME_DIR"

cmake -S . -B "$out/app" -G Ninja -DCMAKE_AUTOGEN_PARALLEL=1 -DZML_GOOGLE_OAUTH_JSON=
cmake --build "$out/app" --target zml -j1
cmake -S tests/theme-entry -B "$out/entry" -G Ninja -DCMAKE_AUTOGEN_PARALLEL=1
cmake --build "$out/entry" --target zml -j1
python3 -B tests/theme-entry/review.py --app "$out/app/zml" \
  --entry-build "$out/entry" --output "$out/review"
```

[启动脚本](../../tests/theme-entry/entry.py) 为每个语言和缩放组合分配全新临时 HOME、XDG 和临时目录，关闭启动时更新、镜像测速和 Java 扫描，使用 Qt offscreen 与 Fusion。测试覆盖普通启动、「系统原生」及九款配色的应用和重启、返回默认、本地 v1 和 v2 ZIP、旧 QSS 与旧 ZIP，以及 `--no-theme` 恢复。应用前检查预览没有修改主窗口。每次进程退出后独立检查临时配置中的主题键。测试不会启动游戏、使用真实账户或执行外部请求。

常规设置专项可接着运行。这个测试目标也使用测试钥匙串。

```sh
cmake -S tests/settings-general -B "$out/general" -G Ninja \
  -DCMAKE_AUTOGEN_PARALLEL=1 -DQt6Keychain_DIR="$PWD/tests/settings-assistant/fakes"
cmake --build "$out/general" --target settings_general_test -j1
printf '%s\n' '{"screens":[{"name":"ZML","width":2560,"height":1800,"logicalDpi":96,"logicalBaseDpi":96,"devicePixelRatio":1}]}' > "$out/screen.json"
export QT_QPA_PLATFORM="offscreen:configfile=$out/screen.json"
for scale in 1 1.25 2
do
  QT_SCALE_FACTOR="$scale" "$out/general/settings_general_test" \
    themePreference versionedThemePackage themeRecovery completeThemeColors \
    languagePreference translatedWidgets hostLayoutAndClose
done
```

还可以按需验证窗口导航、弹出列表与图标绘制。

```sh
cmake -S tests/settings-page -B "$out/layout" -G Ninja -DCMAKE_AUTOGEN_PARALLEL=1
cmake --build "$out/layout" --target settings_page_test -j1
for scale in 1 1.25 2
do
  QT_SCALE_FACTOR="$scale" "$out/layout/settings_page_test" \
    launcherIcons comboPopupRows layoutAndPalette hostNavigationAndClose
done
```

## 覆盖范围与限制

[复核脚本](../../tests/theme-entry/review.py) 运行一项配色检查和六组入口测试。中文和英文各测 100%、125% 和 200% 缩放。每组依次执行 31 个进程阶段，共 186 个阶段。应用和恢复主题时会核对样式表和调色板。默认配色应继续跟随系统。

主窗口使用 1200 × 800 逻辑像素，窄窗使用 720 × 480。脚本会检查普通程序和截图程序在测试前后的 SHA256、文件长度和修改时间。每次运行请使用新的本地输出目录。截图和临时配置仅供本地复核，不随发行包分发。

Qt offscreen 只覆盖应用内部绘制的窗口。检查系统原生窗口装饰和桌面合成效果需要目标平台的桌面环境。此测试不启动游戏，也不验证在线下载、登录或模型回复。
