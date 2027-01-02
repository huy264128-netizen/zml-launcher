# JVM 参数解析与实例配置

`parseJvmArgs(const QStringList &)` 定义在 `JvmArgManager/JvmArgParser.hpp`。
输入必须是已拆分的 JVM argv，不包含 Java 可执行文件、主类或游戏参数。
函数不进行 shell 分词，也不替换 `${...}` 占位符；路径中的空格原样保留。
游戏 JSON 的规则求值和占位符替换应由启动流程处理后再传入。

解析器将 `-cp` 等已知带值选项与后面的值组合成一个 `JvmArg`，同时识别长选项的
`--name=value` 写法。classpath 和 module-path 的别名使用相同 identity；
`-Xmx`、`-Xms`、`-Xss` 按选项互斥，`-D` 按属性名互斥，`-XX:` 按设置名互斥。
`--add-opens` 等可重复项按选项和值去重，不同值会保留。未知项按完整 token 去重。
已知带值选项缺少后续 token 时抛出 `std::invalid_argument`。

```cpp
auto instanceArgs = parseJvmArgs({"-Xmx4G", "-XX:+UseG1GC"});
auto versionArgs = parseJvmArgs({"-cp", classpath, "-XX:+UseZGC"});
auto merged = instanceArgs.mergedOver(versionArgs);
QStringList argv = merged.toArgs();
```

`mergedOver()` 的接收者为旧集合，旧参数和已生效 flags 优先，新参数只补充。
每批待处理项按 priority 从小到大稳定排序；同 identity 保留最先加入的项。
条件不满足的项会被丢弃，不会在后续生成 flag 时重试。
收集器选择的优先级是 0，解锁实验或诊断选项的优先级是 -1，其他参数默认为 100。
编辑器与参数合并逻辑共用 `JvmArgs.hpp` 的收集器列表。可选 G1、ZGC、Parallel、Serial 和 Shenandoah。
手写的 CMS、Epsilon 也参与互斥检查。实际能使用的收集器取决于所选 Java 的版本与构建。

## 分层排除规则

`JvmDenyList` 同时保存 JVM 参数标识、Maven 坐标和已解析的库相对路径。两类规则的生效时间不同。

- 调用 `JvmArgs::applyDenyList()` 后，`mergedOver()` 在接收低优先级参数前检查标识。被排除的参数不产生 flags。合并后的集合累积两侧规则，继续约束更低层；同层或更高层的显式参数保留。实例的 `blockInherited()` 是添加单条标识的快捷方式。
- MMC 和普通版本的 `denyLibraries.json` 共用坐标匹配。版本加载时记录标准路径、下载描述中的自定义路径和对应 native 路径。启动时展开占位符后，`filterLibraryPaths()` 从显式类路径及模块路径中移除这些文件，包括实例手写的路径。其他有效坐标仍在使用的文件保留。库排除不会删除磁盘文件。

例如版本希望移除游戏 JSON 中的堆上限和收集器选择，同时保留用户显式指定的内存：

```cpp
JvmDenyList deny;
deny.denyArgument("-Xmx");
deny.denyArgument("gc");
JvmArgs version;
version.applyDenyList(deny);
auto lower = version.mergedOver(parseJvmArgs({"-Xmx2G", "-XX:+UseG1GC", "-Ddemo=yes"}));
auto merged = parseJvmArgs({"-Xmx4G"}).mergedOver(lower);
// merged.toArgs() 为 {"-Xmx4G", "-Ddemo=yes"}
```

## 实例持久化

`Instance::jvmArguments` 是 `QList<JvmArgConfig>`，通过
`ArrayConfigManager<JvmArgConfig>` 存储在实例目录的 `zml/jvmArgs.json`：

```json
[
  {"arguments": ["-Xmx4G"]},
  {"arguments": ["-cp", "/path with spaces/libraries/*"]},
  {"arguments": ["-Dexample=value"]}
]
```

每个元素保存一组原始 argv，组间按列表顺序展开，再交给同一个解析函数。
不持久化 identity、priority 或生成的 flags，以便读取后按当前解析规则生成。
`ArrayConfigManager` 支持绑定 `QStringList` 字段；字段值必须是纯字符串数组，
类型不符时本次读取失败，并保留当前列表。

发现实例时调用 `readJvmArgsConfig()`；`AppContext::writeConfig()` 保存当前实例列表中的
JVM 参数，也可直接调用实例的 `writeJvmArgsConfig()`。
管理器在每次操作内局部创建，不会在实例移动或复制后遗留对旧列表的绑定。
`Instance::getJvmArgs()` 返回解析后的集合，启动准备时按实例、当前版本的 `jvmArgsOverride`、子版本游戏 JSON、父版本游戏 JSON的优先顺序合并进 `LaunchPlan`。

## 在实例管理中编辑

双击实例后，打开「实例管理 → JVM 参数」，也可从「启动设置」的 Java 高级设置跳转。

| 视图 | 用途 |
| --- | --- |
| 常用设置 | 内存、GC、性能与线程、日志与诊断。选择收集器后显示对应的常用选项。右键控件或点击行末菜单恢复默认或屏蔽。 |
| 全部参数 | 展示所选 Java 报告的 Flag 类型、探测值、启动参数和状态。可搜索、按列排序或只看修改项，双击一项编辑。 |
| 系统属性 | 添加或覆盖 `-D` 属性，支持粘贴 `-Dname=value`。可单独显示 JVM 内置属性和启动器内部属性。内部属性在此表中只读。 |
| 排除列表 | 编辑本实例的屏蔽项。当前版本的 `jvmArgsDeny` 和 Maven 依赖排除项仅供查看。 |
| 原始参数 | 按 argv 编辑实例参数，保留不在常用设置中的选项。 |

打开页面时根据启动设置中的手动选择或自动匹配结果，单独运行所选 Java 的 `bin/java -XX:+PrintFlagsFinal -XshowSettings:properties -version`。探测异步执行，超时为 8 秒，不传实例和版本参数，不修改 Java 扫描行为。可点击「刷新」重试。未找到 Java 或 JVM 不支持这些选项时仍可手动编辑参数。
探测值只代表这次探测进程，游戏实际运行值可能随堆大小、收集器或环境变化。修改所选 Java 后，仍需在「启动设置」中保存 Java 选择。

各项独立继承，页面用当前已加载的版本和本机平台预览常规 JVM 启动。以最大堆内存为例：

| 操作 | 版本指定了 `-Xmx2G` 时的结果 |
| --- | --- |
| 使用默认值（内存框调到 0） | 旁边显示「启动时使用 -Xmx2G」，不把这个值写入实例 |
| 输入 4096 MiB | 启动时用 `-Xmx4096M` 覆盖版本值 |
| 屏蔽 | 不传递 `-Xmx`，由 JVM 决定。点击「恢复默认」重新继承 |

没有显式参数时优先标注「探测值」，缺少探测结果时显示「由 JVM 决定」。版本未加载时无法预览。
预览在路径占位符展开前生成，不包含单次 Quick Play 的条件变化或原生镜像运行参数。
布尔项的「关闭」会显式传递 `-XX:-选项名`，屏蔽则不传该选项。
`MaxHeapSize`、`InitialHeapSize`、`ThreadStackSize` 分别与 `-Xmx`、`-Xms`、`-Xss` 共享参数标识。联动复选框只影响本次编辑，保存的是两个实际参数。

屏蔽项在同一数组中保存为 `{"arguments":[],"blocked":"-Xmx"}`，收集器组用 `gc` 标识。
普通参数组仍只写 `arguments`。每行对应一个 argv 元素，路径中的空格无需另加引号，`--add-opens` 和独立值分两行填写。
编辑框与上方控件双向同步，校验堆大小时也检查继承值。切换实例保留本次窗口内的草稿，点击「保存 JVM 参数」才写入当前实例。
「撤销修改」恢复已保存的配置，「全部恢复默认」清空覆盖和屏蔽，保存后生效。

## 验证

```sh
cmake -S tests/jvm -B build/jvm-tests
cmake --build build/jvm-tests -j2
ctest --test-dir build/jvm-tests --output-on-failure
```
