# Java 安装目录扫描

调用 `AppContext::scanJvm()` 同步扫描并合并到 `jvmList`。
构造上下文本身不扫描。首页根据“启动时扫描”开关调用它，扫描不自动保存配置。
在“设置 → Java 运行时”可以手动扫描或添加 Java 目录。应用更改时，`saveJavaSettings()` 一并保存 Java 列表和相关偏好。
已有条目按真实安装路径匹配，匹配到则更新信息，否则追加；未发现的旧条目仍保留。

Linux 默认检查 `/usr/lib/jvm`、`/usr/lib64/jvm`、`/usr/java`、`/opt/java`、`/opt/graalvm`。
Windows 检查 `ProgramFiles`、`ProgramW6432`、`ProgramFiles(x86)` 下的
`Java`、`Eclipse Adoptium`、`Microsoft`、`Amazon Corretto`、`Zulu`、`BellSoft`、`Semeru`、`GraalVM`。
仅检查这些目录本身及其直接子目录，不递归扫描磁盘、不查询注册表。

有效安装需包含可执行的 `bin/java`（Windows 为 `bin/java.exe`），
以及带非空 `JAVA_VERSION` 的 `release` 文件。名称使用 `IMPLEMENTOR + 版本`，
缺少厂商时使用安装目录名。扫描不启动 Java，因此没有执行验证；
缺少 `release` 的旧版或不完整安装不会被发现。
软链接统一解析为真实路径，避免 `default` 等别名产生重复项。

实例指定 Java 时按该路径准备。自动模式调用 `AppContext::findCompatibleJvm()`，先验证全局首选，
再从候选中选择满足版本要求且架构兼容的运行时。默认按最低主版本筛选。配置了 [`requireJavaOverride`](Version.md#指定允许的-java-主版本) 时只接受集合内的主版本。候选中优先选择最小的兼容主版本，
同一主版本优先较新的补丁。每次匹配重新检查磁盘信息，已删除的安装不会凭缓存入选。实例手动指定的 JVM 不兼容时会停止启动，不自动改选或下载。

[安装或更新 Java](JavaRuntime.md) 会先校验 Temurin 包和安装目录，再通过同一套扫描与合并规则登记到 `java.json`。托管安装由多个实例共享。关闭常用安装目录扫描仍可使用已登记的候选。实例手动选择和全局首选不会被下载操作改写。

开启 [GraalVM 启动](NativeImage.md)后，镜像可复用时跳过工具链匹配。需要构建时，`GraalVMSearch` 依次尝试实例 Java、全局首选、`GRAALVM_HOME`、`JAVA_HOME` 和已登记的 Java 列表。启用自动扫描时还会尝试常见安装目录。仅采用版本和架构兼容且同时带有 Native Image 编译器与采集 Agent 的安装。匹配结果只用于本次启动。

也可以单独扫描指定目录，返回结果而不修改上下文：

```cpp
#include "AppContext/JvmScanner.hpp"

auto found = JvmScanner::scan({"/usr/lib/jvm", "/custom/jdk-21"});
```

验证：

```sh
cmake -S tests/scanner -B build/scanner-tests
cmake --build build/scanner-tests -j2
ctest --test-dir build/scanner-tests --output-on-failure
```
