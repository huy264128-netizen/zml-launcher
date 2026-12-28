# 常规设置子页

[GeneralSettingsSection](../../include/Gui/GeneralSettingsSection.hpp) 是[设置页](../settings-page-contract.md)的默认分类。用户可以选择默认游戏目录、新目录运行方式和界面语言。主题按钮与顶栏共用独立的[主题中心](../themes/THEME-CENTER.md)。主题中心提交成功后立即生效，并保留本页草稿。界面语言的生效方式见[启动器设置](../LauncherSettings.md)。

## 首页与首次设置

`makeGeneralSettingsPage` 注册 `general`，顺序为 10。`HomePage::canModifyGlobalSettings()` 控制写入权限。提交成功后调用 `applyGeneralSettingsChange()` 刷新首页。仅首次完成设置时，随后调用 `setupCompleted` 返回首页并展开入门引导。选择「稍后设置」通过 `setupDeferred` 返回首页，保留首次设置状态。目录、实例和写入权限变化时，`contextChanged()` 重新核对草稿。

## 操作和保存边界

- 首次设置默认收起运行方式、界面语言和主题。展开和收起只改变显示，保留本页草稿。完成首次设置后，这些选项直接显示。
- 日常页面用 `Explicit`，由容器发出应用和取消请求。首次进入时如仍需引导，使用 `Managed`，可直接点“完成设置”接受 `initialGameDirectory()`。稍后设置会丢弃本页草稿，保留 `requireInit`。容器缓存的子页不能修改 `SaveMode`，因此首次完成后这个实例切换为页内“应用”和“取消更改”。下一次日常创建直接使用容器按钮。
- 下拉框从 `context.minecraftDirs` 按真实路径去重，切换已登记目录时显示该目录的运行方式。可选择已有目录，或先选择父目录，再编辑建议的新目录名 `.minecraft`。也可直接填绝对路径。保存时将该目录登记并设为默认，保留其余目录。没有删除目录或移除登记操作。
- 空路径、相对路径、Qt 资源路径、文件路径、失效的已登记目录或被改指的符号链接不能提交。新路径沿最近的已存在父目录核对实际目标，选择“新建目录”不会预先创建文件。写入时用 `DotMinecraft::create` 准备游戏目录。已登记目录按真实路径识别，保留各自的 `launchMode`。只有新登记的目录采用 `populateLaunchModes` 中选择的默认键。
- 无草稿时重新读取上下文。有草稿时刷新目录项和权限，保留输入。提交时检查默认目录、默认运行方式、首次状态及所选目标。遇到冲突保留草稿，用户可以取消后重新编辑。无关的外部新增目录和既有目录的运行方式变动按最新上下文保留。这个接口依赖应用内同步后的 `AppContext`，不会主动重读账号、监控磁盘配置或调用 `writeConfig()`。
- 提交从最新 `context.settings` 复制候选，保留当前主题，更新 `defaultDirectory`、`defaultLaunchMode` 和 `language`，传入最新 `context.jvmList` 调用 `saveLauncherSetup`。该 API 暂存并共同提交 `launcher.json`、`java.json`、`dotMinecraft.json`，成功后才更新内存和初始化标志。失败时保留草稿并允许重试。已创建的目录可能保留，取消不会删除磁盘数据。多文件事务的恢复边界见[首次设置与日常启动](../LauncherSettings.md)。

## 测试

```sh
cmake -S tests/settings-general -B build/settings-general-tests
cmake --build build/settings-general-tests -j2
ctest --test-dir build/settings-general-tests --output-on-failure
```
