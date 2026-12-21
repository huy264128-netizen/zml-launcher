# Java 安装目录扫描

调用 `AppContext::scanJvm()` 同步扫描并合并到 `jvmList`。
它不会在构造上下文时自动执行，也不自动保存配置；需要保存时调用已有的 `writeConfig()`。
已有条目按真实安装路径匹配，匹配到则更新信息，否则追加；未发现的旧条目仍保留。

Linux 默认检查 `/usr/lib/jvm`、`/usr/lib64/jvm`、`/usr/java`、`/opt/java`。
Windows 检查 `ProgramFiles`、`ProgramW6432`、`ProgramFiles(x86)` 下的
`Java`、`Eclipse Adoptium`、`Microsoft`、`Amazon Corretto`、`Zulu`、`BellSoft`、`Semeru`。
仅检查这些目录本身及其直接子目录，不递归扫描磁盘、不查询注册表。

有效安装需包含可执行的 `bin/java`（Windows 为 `bin/java.exe`），
以及带非空 `JAVA_VERSION` 的 `release` 文件。名称使用 `IMPLEMENTOR + 版本`，
缺少厂商时使用安装目录名。扫描不启动 Java，因此没有执行验证；
缺少 `release` 的旧版或不完整安装不会被发现。
软链接统一解析为真实路径，避免 `default` 等别名产生重复项。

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
