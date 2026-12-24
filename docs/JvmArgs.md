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
`Instance::getJvmArgs()` 返回解析后的集合，启动准备时按实例、子版本、父版本的优先顺序合并进 `LaunchPlan`。

在首页双击选择实例，打开“启动设置”里的“编辑内存、垃圾收集器和 JVM 参数”。
内存以 MiB 输入，控件与下方原始参数双向同步。每行是一个 argv 元素，包含空格的路径无需再加 shell 引号。
例如 `--add-opens` 和它的值分别占一行。保存时校验带值选项及堆大小，写入成功后才更新内存。

## 验证

```sh
cmake -S tests/jvm -B build/jvm-tests
cmake --build build/jvm-tests -j2
ctest --test-dir build/jvm-tests --output-on-failure
```
