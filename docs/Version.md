# 版本 JSON 与启动准备

`Version::loadJson()` 加载 `<版本目录>/<目录名>.json`，与 `Version::config` 指向的
ZML 配置文件分开。返回 `std::expected<void, VersionError>`；解析失败保留上一次加载的数据。
只读取本地文件，不下载、不写配置、不执行 Java。
若 ZML 版本配置存在，也读取其中的 `managed` 标志；该配置损坏时同样返回错误，不覆盖旧状态。
`canUseForIndependentInstance()` 要求版本已加载且 `managed` 标志为 true，与目录名无关。
独立实例在关联版本和准备启动时都会检查托管标志，只能复用由启动器管理的托管版本。
ZML 配置中的 minecraftVersion 和各加载器版本字段会恢复到 VersionSpec；加载器安装后仍保留原版版本身份。
`resolvedJson()` 导出已解析的启动元数据快照（含完整 downloads、规则和合并后的参数/依赖），用于加载器安装；不下载文件。

`Version::prepareLaunch(const LaunchContext&) const` 检查本地安装、准备 natives 并返回
`std::expected<LaunchPlan, VersionError>`。它是同步文件操作，资源多时应放在工作线程执行，
期间不要同时修改版本对象或输入上下文。

```cpp
Version version(appContext);
version.directory = QDir(minecraft.dotMinecraftDirectory.filePath("versions/1.20.1"));
auto loaded = version.loadJson();
if (!loaded) {
    // 使用 loaded.error().code / path / message 显示错误。
    return;
}

LaunchContext input;
input.minecraftDirectory = minecraft.dotMinecraftDirectory;
input.gameDirectory = instance.directory;
input.javaHome = instance.selectedJvm;
input.instanceJvmArguments = instance.getJvmArgs();
const auto account = player.launchAccount(); // 来自已完成认证的微软账号
if (!account) return;
input.account = *account;
auto prepared = version.prepareLaunch(input);
if (!prepared) {
    // prepared.error().path 指出缺失、损坏或无效的文件。
    return;
}

auto *runner = new JvmGameRunner(appContext, minecraft, instance, *prepared, owner);
// 也可以 new JniProcessGameRunner(appContext, minecraft, instance, *prepared, owner)。
// 先连接 sendLog 和 streamFinished，再调用 runner->launch()。
```

## 解析与继承

解析主类、客户端描述、libraries、assets/index、日志配置、Java 版本要求、现代
`arguments.jvm/game` 和旧版 `minecraftArguments`。规则及占位符保留到准备阶段求值。
支持目录重命名：本地 JSON/JAR 根据物理目录名定位，参数中的版本名称使用 JSON 的 `id`。

`inheritsFrom` 从当前版本的兄弟目录加载父版本，检查父版本缺失、循环和超过 64 层的继承。
子版本覆盖标量及对应的客户端、资源、日志、Java 描述；没有自己的客户端时复用父版本 JAR。
`jar` 字段可显式引用兄弟版本的 JAR。

依赖按 `group:artifact:classifier@extension` 合并，版本号不同仍视为同一依赖：
子版本该坐标的整组条目覆盖父版本；同一层具有不同规则的条目不会互相删除。
没有 `downloads.path` 的库支持从 Maven 坐标推导本地路径。

现代游戏参数依次追加父、子参数；旧版字符串支持引号和空参数，不进行 shell 展开。
JVM 参数使用现有 `JvmArgs` 合并，优先级为实例参数 > 子版本 > 父版本 > 必需默认项。
`-Djava.class.path=...` 与 `-cp` 使用同一个互斥 identity。

## 准备行为

- 检查 Java 安装目录的 `bin/java[.exe]` 和 `release`，校验最低主版本；有 `OS_ARCH` 时检查目标架构。
- 按 OS 名、精确架构（支持常见别名）、OS 版本正则、features 筛选规则。存在规则时默认不允许，最后匹配的规则决定结果；未提供的 feature 为 false。
- 检查客户端、选中依赖、native JAR、资源索引及其全部对象、日志配置文件。声明的大小始终检查；`verifyHashes` 默认为 true，有 SHA-1 描述时也检查内容。
- 为旧式资源索引重建 `assets/virtual/<id>` 和/或实例 `resources`，按索引标志决定。不会下载缺失文件。
- 为旧版 classifier natives 及常见现代 `natives-*` artifact 解压 ZIP；现代 native artifact 同时保留在 classpath，供库自身的资源加载器使用。
- 补齐 classpath、native 路径、日志 JVM 参数，替换账号、目录、版本和窗口尺寸等占位符；未知占位符明确报错。

`LaunchAccount` 是已准备好的账号快照，不依赖 `Profile` 的占位启动方法。
默认不启用 demo/custom-resolution/quick-play 等 features。
需要时在 `platform.features` 开启，并在 `extraPlaceholders` 填写 quick-play 等扩展值。
内建占位符不能被扩展值覆盖。返回的计划包含访问令牌，不应持久化或打印完整参数。

`LaunchPlan` 保存 Java、工作目录、JVM 参数、主类及游戏参数。两个 Runner 都复制计划，
不再读取实例中可能发生变化的 Java 或工作目录设置。

## natives 生命周期和限制

每次准备在 `<实例>/zml/natives/launch-XXXXXX` 创建独立临时目录。
计划的 `nativeWorkspace` 共享持有目录，最后一个副本销毁时自动删除；
Runner 持有计划，JNI 工作线程额外持有租约，Runner 析构不会提前删除仍在使用的文件。
调用方应保持租约，不要手动移除目录或关闭临时目录的自动清理。

解压拒绝绝对路径、父目录跳转、反斜杠/驱动器路径、软/硬链接和非常规条目，
跳过 `META-INF/` 及 `extract.exclude` 前缀。单个 ZIP 最多 256 MiB，
一次准备的展开数据最多 512 MiB，条目数最多 100000；失败会清理本次 native 临时目录。
旧资源映射和已创建的普通目录不做整体回滚。

这里只负责已有安装的本地准备，不执行加载器安装器/处理器、解包客户端下载、补全下载或自动选 Java。
`installationPlan()` 返回与启动准备相同的目标文件和校验描述，供 `GameInstaller` 下载或修复使用；
准备接口本身依然不访问网络。
`loadJson()` 本身不更新实例关联；`AppContext::initializeInstances()` 已负责发现和关联版本，
`Instance::generateBootArg()` 返回统一计划。启动 UI 及后台控制器见 [OfflineLaunch.md](OfflineLaunch.md)。
JNI 仍保持进程 cwd；native/资源路径应保持绝对路径。运行时不得用异平台计划或不匹配架构的 JVM。
Linux 上的原版游戏验证见[登录与启动游戏](OfflineLaunch.md#真实账号验证)。Windows 实机启动仍待验证。

## 验证

```sh
cmake -S tests/version -B build/version-tests
cmake --build build/version-tests -j2
ctest --test-dir build/version-tests --output-on-failure
```

覆盖继承与事务性失败、规则、参数覆盖、旧版参数、Java 要求、缺失/损坏文件、资源映射、
日志配置、natives 解压/生命周期和不安全 ZIP。还将生成的计划交给外部 Java 运行测试主类；
`tests/jni` 的 normal 测试同样通过版本解析和准备生成计划，再使用 JNI 运行。
