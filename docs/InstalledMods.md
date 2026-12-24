# 已安装模组管理

在「实例管理」中双击已有实例，打开「模组管理」。独立实例和版本实例都能管理各自的模组。新建实例需先保存。对版本实例进行模组操作不会改动版本 JSON、客户端 JAR 或加载器设置。

## 常用操作

- 用名称、Mod ID、文件名或项目 ID 搜索。可按列排序，按启用状态或警告筛选。每行对应一个 JAR，文件提供的所有 Mod ID 一同启用或禁用。
- 选择「添加本地」或拖入 JAR。确认框会列出未识别清单、重复 ID 和加载器差异等提示。导入复制本地文件，保留源文件。目标同名、内容重复或无法读取为 ZIP 的文件会报错。只添加可信模组，启动游戏时会执行其中的代码。
- 「下载模组」跳到[资源下载](ModSource.md)并选择当前实例。选择兼容发布后，如果禁用目录已有内容哈希吻合的文件，确认计划会列出「启用已有文件」。确认后重新校验并移动，不重复下载。其他已禁用版本保留。
- 勾选状态、使用底部按钮或右键菜单可切换启用状态。按住 Ctrl 或 Shift 多选，Ctrl+A 全选筛选后的行，空格逐项反转所选状态。双击查看详情，右键可复制 ID、文件路径或打开已知的 Modrinth 项目。
- Delete 或「卸载」需要确认。卸载删除当前实例中的文件，禁用则保留文件。修改或移除包含方块、物品的模组前，建议先备份存档。
- Ctrl+F 聚焦搜索，F5 刷新。外部改动后应刷新再操作。批量更改逐文件执行，个别失败不会撤销成功项。底部显示第一条错误，悬停可查看其余原因。

重复 ID 也可能来自清单声明的别名。加载器和 ID 提示只依据已识别的顶层清单，无法证明模组能一起运行。禁用或卸载不会自动处理其他依赖它的文件。

## 文件与索引

| 位置 | 用途 |
| --- | --- |
| `<实例>/mods/` | 启用中的 JAR |
| `<实例>/zml/disabled-mods/` | 禁用的 JAR，仍保留原始文件名和硬链接 |
| `<实例>/zml/mods.json` | 模组元数据缓存及下载来源 |
| `<游戏根>/.modlib/` | 多个实例共用的已下载文件 |

[InstanceModIndex](../include/ModLibrary/InstanceMods.hpp) 只扫描两个实例目录的直接子文件。磁盘位置决定状态。同名文件可分别显示，移动时禁止覆盖。旧记录缺少 `enabled` 时按启用读取。文件身份仅在运行时使用。缓存缺失时可重新提取 JAR 清单并检查库链接，但不保证恢复在线项目和发布 ID。

`records()`、`modIds()`、`findByModId()` 和 `findByProject()` 默认查询启用项。传入 `ModScope::Disabled` 或 `ModScope::All` 可查询其他范围。哈希查询结果中的 `disabledFiles` 单独保存禁用路径。

[InstanceModManager](../include/ModLibrary/InstanceModManager.hpp) 在工作线程使用值快照。修改前检查文件名、大小、修改时间、文件身份和已声明的库链接。启用与禁用仅在同一文件系统内移动目录项，绝不覆盖目标。库文件调用 `ModLibrary::uninstall()` 解除链接，校验失败会停止，最后一个库外链接移除后回收库文件。详情中的库外硬链接数也包含其他工具创建的链接。

同一启动器进程内，启动、运行、安装与批量修改按实例互斥。批量操作在私有记录表中收集结果，最后统一保存。若文件已更改但索引保存失败，界面提示原因，解决写入问题后刷新。不要在操作期间用其他程序同时替换文件、移动目录或原地编辑共享 JAR。

## 本地验证

```sh
cmake -S tests/modlibrary -B build/modlibrary-tests
cmake --build build/modlibrary-tests -j2
ctest --test-dir build/modlibrary-tests --output-on-failure
cmake -S tests/offline -B build/offline-tests
cmake --build build/offline-tests -j2
ctest --test-dir build/offline-tests -R 'offline_(installedMods|modHashIndex|controllerLifecycle|windowControls)$' --output-on-failure
```

以上测试使用临时目录和本机模拟服务。仅测试本地文件管理和安装计划时，可运行 `build/modlibrary-tests/modinstall_test --local-only`，无需监听本机端口。
