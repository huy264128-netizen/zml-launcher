# 版本 JSON 与启动准备

`Version::loadJson()` 加载 `<版本目录>/<目录名>.json`，与 `Version::config` 指向的
ZML 配置文件分开。返回 `std::expected<void, VersionError>`；解析失败保留上一次加载的数据。
只读取本地文件，不下载、不写配置、不执行 Java。
若 ZML 版本配置存在，也读取其中的 `managed` 标志；该配置损坏时同样返回错误，不覆盖旧状态。
`canUseForIndependentInstance()` 要求版本已加载且 `managed` 标志为 true，与目录名无关。
独立实例在关联版本和准备启动时都会检查托管标志，只能复用由启动器管理的托管版本。
ZML 配置中的 minecraftVersion 和各加载器版本字段会恢复到 VersionSpec；加载器安装后仍保留原版版本身份。
`resolvedJson()` 导出已解析的启动元数据快照（含完整 downloads、规则和合并后的参数/依赖），用于加载器安装；不下载文件。

## 指定允许的 Java 主版本

在当前版本的 `versions/<名称>/zml/version.json` 中可加入以下字段，原有配置项照常保留。

```json
{
  "requireJavaOverride": [17, 21, 25, 26]
}
```

该集合替代游戏 JSON 中 `javaVersion.majorVersion` 的最低版本要求。示例允许 Java 17、21、25、26，拒绝 18 和 27。补丁版本不限，系统架构检查照常执行。字段必须是非空、无重复的正整数数组，顺序不影响选择。空数组、字符串、布尔值、小数和超出正整数范围的值会导致加载失败。删除字段即可恢复原来的最低版本规则。

只读取当前版本的 ZML 配置。子版本仍会继承父版本游戏 JSON 内的 Java 要求，不继承父版本的覆盖集合。配置不改变 VersionSpec 的匹配方式，同一托管版本的所有使用者共用此设置。修改后重新加载游戏目录。

`Version::javaRequirement().accepts(major)` 用于兼容性判断。存在集合时，`requiredJavaMajorVersion()` 只报告集合中的最小值。`resolvedJson()` 保留原版 Java 元数据。自动选择和手动路径检查见[运行时匹配](JvmScanner.md)，自动补装范围见[安装 Java](JavaRuntime.md)。

## 版本 JVM 参数覆盖

当前版本的 `zml/version.json` 可通过 `jvmArgsOverride` 提供已分词的 JVM 参数，例如 `["-Dfile.encoding=UTF-8", "--add-opens", "java.base/java.lang=ALL-UNNAMED"]`。每个元素是一个非空字符串，带值选项必须完整。覆盖项按参数合并，未冲突的游戏 JSON 参数继续生效。子版本不继承父版本的 ZML 覆盖项。

同一配置文件中的 `jvmArgsDeny` 可排除游戏 JSON 和启动器默认层的选项。数组元素是解析后的参数标识，例如 `["-Xmx", "gc", "-Dexample", "-XX:AlwaysPreTouch"]`。使用属性名或选项名，不附带值；`gc` 对应所有显式选择的收集器。当前版本的 `jvmArgsOverride` 和实例显式参数优先，子版本不继承父版本的排除配置。缺失或空数组不排除参数。修改共享 MMC 的配置会影响身份校验。

MMC 组件的 `+jvmArgs` 在导入时写入该字段，参与共享版本身份计算。旧共享 MMC 在通过原有校验后，将最外层 `arguments.jvm` 作为覆盖项读取，不改写磁盘和实例关联。可通过 `Version::jvmArgsOverride()` 读取。重新导入含此类补丁的旧包会生成新的版本摘要。

## 共享 MMC 版本身份

`VersionSpec.mmcPatchHash` 在托管版本的 `zml/version.json` 和独立实例的 `zml/config.json` 中使用同名字段。旧配置缺失或空字符串表示普通版本。非空值是小写十六进制 SHA-256，直接参与相等比较和哈希，不能靠相同 Minecraft 和 Forge 版本替代。

导入器按固定格式对有序组件、转换后的运行时 JSON、父版本元数据链、基础客户端及本地库内容摘要、版本配置与排除列表计算摘要。普通模组、存档、实例 JVM 选项、包名、解压路径、ZIP 条目排序不参与。读取时重算身份并核对本地依赖；损坏时拒绝关联。摘要用于识别内容，不证明来源可信。缺失时需要原包，不会通过普通安装流程创建同名加载器。

## 版本局部依赖

在 `versions/<名称>/zml/version.json` 中加入布尔字段 `"enableLibOverride": true` 即可启用。字段缺失或为 `false` 时仍只用游戏根目录的 `libraries/`。该设置属于当前 Version，不参与 VersionSpec 匹配，也不从父版本继承。

启用后，`installationPlan()` 对合并后的每个适用依赖（含父版本依赖和平台 native）按下载描述的 `path` 或 Maven 坐标计算相对路径。比如 `demo:local:1` 先查 `versions/<名称>/libraries/demo/local/1/local-1.jar`，缺失时查 `libraries/demo/local/1/local-1.jar`。子版本不查父版本的局部目录。局部路径包含链接或文件类型不对会报错。

启动、安装检查和 JSON 修复使用同一个解析结果。命中的局部文件仍按描述校验，损坏不会触发全局回落。有下载来源时修复写回命中位置。包内自带的 JAR 没有下载地址，损坏时需恢复原件。客户端、assets 和单目录占位符 `${library_directory}` 的含义不变，混合来源的完整路径由 `${classpath}` 给出。模块路径中以 `${library_directory}/` 开头的已声明依赖按文件选择目录。此开关不改变安装器构建加载器时使用的工具仓库。

## 按版本排除依赖

完整 MMC 包替换旧依赖时生成的排除列表沿用原有文件和摘要格式。加载时与 JVM 参数排除共用 [JvmDenyList](JvmArgs.md#分层排除规则)，库坐标和参数标识分别匹配。

在当前版本的 `versions/<名称>/zml/denyLibraries.json` 写入 JSON 字符串数组。例如，使用其他 LWJGL 实现的版本可按需排除旧坐标。

```json
[
  "org.lwjgl.lwjgl:lwjgl:2.9.1",
  "org.lwjgl.lwjgl:lwjgl_util:2.9.1",
  "org.lwjgl.lwjgl:lwjgl-platform:2.9.1"
]
```

- 文件与 `version.json` 同目录。缺失或 `[]` 表示不排除，重复项按集合处理。加载版本时读取，修改或删除后重新加载生效。无效格式、非普通文件或超过 1 MiB 时加载失败，保留上次成功的快照。
- 使用 `group:artifact:version[:classifier][@extension]`，区分大小写，省略扩展名等价于 `@jar`，不支持通配符和版本范围。完整匹配库声明的 `name` 会排除整条声明及其附带的 natives。只排除其某个 native 时写展开后的分类器，如 `demo:core:1:natives-linux-64`。独立声明的其他分类器、版本或扩展名不受影响。
- 先按原规则合并父子游戏 JSON，再应用当前版本的列表，不继承父版本的列表。排除子版本替换项不会恢复父版本旧项。列表对使用同一 Version 的所有实例生效，独立于 `enableLibOverride`，不改变磁盘上的库文件。
- 安装检查、修复、启动类路径和 native 解压共用筛选结果。显式 JVM 类路径和模块路径也会移除指向已排除库的具体文件项，仍被其他有效坐标使用的文件保留。无需改写游戏 JSON。列表不控制加载器安装工具、目录通配符或模组自行加载的文件。

## 启动准备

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
JVM 参数使用现有 `JvmArgs` 合并，优先级为实例参数 > 当前版本 jvmArgsOverride > 子版本 > 父版本 > 必需默认项。
`-Djava.class.path=...` 与 `-cp` 使用同一个互斥 identity。

## 准备行为

- 检查 Java 安装目录的 `bin/java[.exe]` 和 `release`，校验主版本要求；有 `OS_ARCH` 时检查目标架构。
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
