# 版本清单与游戏安装

`GameInstaller` 已实现版本清单、原版安装、JSON 修复，以及 Forge/NeoForge 客户端安装。
其他加载器安装接口仍为预留。首页展示安装任务，但完整加载器选择/安装界面及启动时自动安装加载器尚未接入。

## 原版安装

```cpp
// 默认构造仍会获取全部清单。只使用安装接口时可禁用自动清单请求。
GameInstaller installer(downloadManager, nullptr, false);
QObject::connect(&installer, &GameInstaller::installationTaskAdded,
                 &downloadList, [&downloadList](const QString &, DownloadTaskPtr task) {
    downloadList.addTask(task);
});
QObject::connect(&installer, &GameInstaller::installationFailed,
                 owner, [](const QString &name, const QString &error) {
    // 显示安装失败原因；已校验通过的文件保留，可再次调用安装接口重试。
});
QObject::connect(&installer, &GameInstaller::installationFinished,
                 owner, [&](const QString &name) {
    appContext.initializeInstances(minecraft); // 此时再刷新实例列表。
});
installer.installVanilla(minecraft, selectedVersion, "my-vanilla", false);
// installer、downloadManager 必须保持有效到操作完成。
```

`minecraft.dotMinecraftDirectory` 必须是显式的绝对路径；目标安装在该根目录内：

| 内容 | 路径 |
| --- | --- |
| 版本 JSON / 客户端 | `versions/<名称>/<名称>.json` / `.jar` |
| 普通库、旧式 classifier / 新式 native JAR | `libraries/<元数据或 Maven 路径>` |
| 资源索引 | `assets/indexes/<id>.json` |
| 资源对象 | `assets/objects/<hash前两位>/<完整hash>` |
| 日志配置 | `assets/log_configs/<id>` |
| ZML 托管标志 | `versions/<名称>/zml/version.json` |

`installVanilla()` 下载并检查清单指向的版本 JSON，校验清单提供的 SHA-1，并确认 JSON id
与所选原版一致。目标名称可以与上游 id 不同，JSON 内的 id 保持原样，本地 JSON/JAR 使用目标名称。
已属于其他版本或继承版本的同名目标会报错，不会替换为原版。
客户端、依赖、索引、资源对象和日志配置全部完成后才发布新版本 JSON。

`installJson(minecraft, version, managed)` 读取已有本地 JSON，修复缺失/损坏的客户端、库、
native JAR、资源和日志配置。父版本 JSON 必须已经存在，沿用解析后的继承关系与依赖覆盖规则；
不会下载未知父版本，也不执行 Forge 等加载器处理器。`version.directory` 必须位于所选根目录的
`versions/<名称>`；调用方须保持该 Version 对象有效且不移动到完成/失败通知。
成功后更新传入对象的 `spec.managed`、`IsManaged` 和配置路径。

`managed` 写入独立的 ZML `version.json`，不会修改上游版本 JSON；保留已有配置中的其他字段。
独立实例引用还要求目录名称以 `[Managed]` 开头。`DotMinecraft::launchInstance()` 的自动安装
统一使用 `[Managed]<Minecraft 版本号>` 作为 versionName 并传入 managed=true；
显式调用 installVanilla/installJson 时不会擅自重命名调用方指定的版本，调用方需要同时满足命名与标志条件。
`Version::loadJson()` 会恢复该标志。独立托管实例的完整管理流程仍未实现。

## 安装任务与失败行为

- `installationStarted(name)`：取得游戏目录安装锁，开始安装。
- `installationProgress(name, completedFiles, totalFiles)`：已校验可用的文件数，包含复用的缓存；解析资源索引后总数会增加。
- `installationTaskAdded(name, task)`：每个真实后端下载任务，可交给 `DownloadListWidget::addTask()`。
- `installationFinished(name)` / `installationFailed(name, error)`：每次请求的最终结果。
- `isInstalling()`：此安装器是否有在途安装。同一安装器只接受一个安装；同一游戏目录另有跨安装器/进程的非阻塞锁。

安装与启动共用 `Version::installationPlan()` 的规则、路径和 native 分类，按当前 Windows/Linux
平台筛选依赖。旧 Maven 描述缺少 artifact URL 时使用库的 `url` 或官方库地址推导路径。
资源按内容 hash 去重，相同 hash 但冲突的大小元数据会失败。

现有文件先在后台校验，有声明的大小和 SHA-1 都会检查；只有缺失/不匹配的文件才下载。
没有校验元数据的旧式库只能检查存在性、非空及可读性，不推断额外 SHA-1。
下载全部通过 `DownloadManager`，最多同时处理六个下载/验证项；每 250ms 刷新任务，
三分钟没有进展会报错，暂停期间不计入停滞超时。

后端写入各任务独立的临时目录。下载成功后先校验临时文件，再用 `QSaveFile` 原子替换目标，
不会先删除旧文件；错误内容不发布到正式位置。写路径拒绝目录跳转、根目录外路径和根目录内的链接。
文件校验、复制及资源计划生成在 Qt Concurrent 线程池执行，不跨线程读写下载任务对象。

失败保留已经验证的共享文件以供重试，不回滚缓存；配置与版本 JSON 是分别原子写入，不提供多文件事务。
安装器提前销毁后停止新任务和后续发布；由于下载后端接口没有取消操作，已发出的下载仍可继续。
其临时目录保留到后端任务结束，不能在请求失败时立即删除。

安装只下载 native 压缩包；实际解压和旧资源映射由 `Version::prepareLaunch()` 在启动前执行，
保持 [Version.md](Version.md) 的独立 native 目录生命周期。安装不要求先选择 Java 或账号。

## Forge / NeoForge 客户端

```cpp
GameInstaller installer(downloadManager, owner, false);
installer.javaHome = "/path/to/jdk"; // 或 java 可执行文件；只在有本地处理器时需要
installer.installForge(minecraft, vanillaTarget, "47.4.0", true);
// 或 installer.installNeoForge(minecraft, vanillaTarget, "21.1.172", true);
```

目标是已存在的干净原版版本目录，API 在该目标上安装，不擅自改名；
独立实例目标应事先使用 `[Managed]` 前缀，并按 Minecraft/加载器版本分配不同目录，避免覆盖共享原版。
一次只选一种加载器；已经记录了加载器的目标会明确拒绝再次叠加，升级/重装应从干净原版目标开始。
传入的 Version 及其 AppContext 必须保持有效，不可移动，直至完成或失败通知。

流程如下：

1. 从 Forge / NeoForged 官方 Maven 下载 installer 的 SHA-1 和 JAR，校验后在独立暂存目录解析。
2. 支持旧版 Forge `install/versionInfo` 及内嵌 universal JAR；现代安装包读取 `version.json`、
   `libraries`、`data` 和 `processors`。安装包声明的 Minecraft 版本必须与目标一致。
3. 继承目标原版元数据并使用 Version 的解析规则合并，生成无暂存目录依赖的最终 JSON。
   运行库和处理器依赖均经 `Version::installationPlan()` 筛选；内嵌 Maven 文件先校验，再下载缺失依赖。
4. 仅运行 client 或未指定 sides 的处理器。支持 Maven 坐标、数据文件、字符串字面量和标准 token，
   从 JAR manifest 获取 Main-Class，以独立 `java -cp` 子进程依次执行，不启动安装器 GUI。
   `DOWNLOAD_MOJMAPS` 转为 DownloadManager 的 client_mappings 下载，Java 不执行这个联网任务；
   其他未支持的 DOWNLOAD_* 任务明确失败。
5. 处理器有声明 outputs 时逐项校验 SHA-1；没有哈希的标准 --output/--slim/--extra 也检查产物存在且非空；之后验证运行依赖，再原子发布生成的库文件。
   所有处理完成后才发布目标 JSON 和 ZML 配置，更新传入 Version 的快照。

校验、提取、依赖复制和 Java 等待均在后台执行，DownloadTask 始终在 Qt 所属线程访问。
Java 默认从 AppContext 的兼容 JVM 中按主版本由低到高选择，再尝试 PATH；显式 javaHome 不可用时不会静默换用其他 Java。
每个处理器最多运行 15 分钟；销毁安装器会取消后续工作并请求后台结束处理器子进程，GUI 不阻塞。
在途下载及校验/处理器使用的暂存目录，必须等工作结束后才清理。

成功时持久化 `minecraftVersion`、`forgeVersion` 或 `neoforgeVersion` 及 managed 标志；
Version::loadJson() 会恢复这些字段，内容匹配不会把加载器版本当成 Minecraft 版本。
安装失败不更新调用方 Version，已验证的依赖缓存保留；配置和 JSON 仍是分别原子提交，不构成跨文件事务。
Windows 使用相同 QProcess 参数列表和平台依赖规则，但 Windows 实机尚未验证。

官方处理器输出校验保留开启。某些 Linux 的系统 zlib-ng 会让 Forge 生成不同压缩字节，导致
SHA-1 不一致，上游也有[已记录的问题](https://github.com/MinecraftForge/Installer/issues/80)。
此时返回带期望/实际哈希的错误，不会跳过校验。应检查所选 Java 使用的 zlib 实现。

格式参考 [Forge install_profile 定义](https://github.com/MinecraftForge/Installer/blob/2.0/src/main/java/net/minecraftforge/installer/json/Install.java)
和[官方处理器实现](https://github.com/MinecraftForge/Installer/blob/2.0/src/main/java/net/minecraftforge/installer/actions/PostProcessors.java)。

## 安装验证

```sh
cmake -S tests/installer -B build/installer-tests
cmake --build build/installer-tests -j2
ctest --test-dir build/installer-tests --output-on-failure
```

默认使用内存下载后端，覆盖原版安装后启动 Java 测试主类、继承修复、缓存复用、校验失败、
managed 配置、路径检查、并发限制及安装器销毁时的临时文件生命周期，不访问网络。
有 aria2c 时可显式执行本机 HTTP + aria2 RPC 集成测试（只传输测试数据）：

```sh
ZML_TEST_ARIA=1 ./build/installer-tests/install_test liveAriaSmoke
```

Linux 上已通过该真实 aria2 + 本地 HTTP 集成检查。Windows 实机尚未验证。

## 使用

```cpp
GameInstaller installer(downloadManager); // 自动启动全部清单获取，不等待完成。
QObject::connect(&installer, &GameInstaller::ready,
                 &installer, [&installer](int type) {
  if (type == GameInstaller::Fabric) {
    const QStringList versions = installer.fabric.value("1.20.1");
    // 使用版本列表更新界面。
  }
  if (installer.completedManifests.all()) {
    // 八种清单最近一次获取均已成功。
  }
});
QObject::connect(&installer, &GameInstaller::manifestFetchFailed,
                 &installer, [](const QString &source, const QString &error) {
  qWarning() << source << error;
});
// 调用方必须让 installer 存活到收到结果，且 Qt 事件循环需要持续运行。
```

构造函数依次调用全部八种 `fetch*Manifest()` 后立即返回，不等待下载或解析完成。
下载通过事件循环异步启动，构造后即可连接结果信号。后续仍可显式调用获取函数刷新清单。

`DownloadManager` 必须比安装器存活更久，二者在同一 Qt 线程中使用。原版清单通过
`fetchVanillaManifest()` 获取，成功后先替换四个分类列表，再发出 `ready(GameInstaller::Vanilla)`。

所有清单共用 `ready(int type)`。`ManifestType` 枚举编号和
`completedManifests`（`std::bitset<8>`）的位索引一致：

| 编号 | 枚举 | 清单 |
| --- | --- | --- |
| 0 | `GameInstaller::Vanilla` | 原版 |
| 1 | `GameInstaller::Forge` | Forge |
| 2 | `GameInstaller::NeoForge` | NeoForge |
| 3 | `GameInstaller::Fabric` | Fabric |
| 4 | `GameInstaller::OptiFine` | OptiFine |
| 5 | `GameInstaller::LiteLoader` | LiteLoader |
| 6 | `GameInstaller::Rift` | Rift |
| 7 | `GameInstaller::CleanroomLoader` | CleanroomLoader |

完成位初始全为 0，开始刷新时清零对应位，缓存更新成功后置 1，再发出 `ready(type)`。
下载或解析失败时保持 0，并保留旧缓存。`completedManifests.test(GameInstaller::Fabric)`
查询单种清单的状态，`completedManifests.all()` 判断八种清单最近一次获取是否全部成功。
尚未开始、进行中和失败的清单均为 0，失败原因由 `manifestFetchFailed` 信号提供。

各个 `fetch*Manifest()` 都不接收 Minecraft 版本号。每次获取完整清单，解析后按 Minecraft
版本分组，整体替换对应 `QHash<QString, QStringList>`，再发出 `ready(int type)`。
只需获取一次，之后查询不同游戏版本均直接访问内存；再次显式调用获取函数才会刷新。
刷新成功会清除新清单中已不存在的旧键，下载或解析失败则保留整个旧缓存。

列表去重并沿用数据源顺序，不保证第一项是最新版本。收到成功信号后，缺少某个键表示完整
清单不包含该游戏版本；容器为空不能单独用来判断请求是否完成。直接修改公开缓存不会自动发出信号。

内部 `fetchManifest()` 返回 `QFuture<std::expected<QList<QByteArray>, QString>>`，
异步提供下载好的完整文件。各个 `fetch*Manifest()` 通过 `then()` 直接解析返回内容，
再更新自己的缓存并发出结果信号。公共下载代码不负责解析，也不根据加载器类型分派。

## 数据源与版本号

| 清单 | 数据源 | 缓存的加载器版本号 |
| --- | --- | --- |
| 原版 | [Mojang v2 manifest](https://piston-meta.mojang.com/mc/game/version_manifest_v2.json) | 原版版本 ID |
| Forge | [官方 Maven JSON 索引](https://files.minecraftforge.net/net/minecraftforge/forge/maven-metadata.json) | 去掉 Minecraft 前缀，保留分支后缀，例如 `10.13.4.1614-1.7.10` |
| NeoForge | [官方 neoforge Maven XML](https://maven.neoforged.net/releases/net/neoforged/neoforge/maven-metadata.xml) 和 [官方 forge Maven XML](https://maven.neoforged.net/releases/net/neoforged/forge/maven-metadata.xml) | 按官方版本号前缀分组；旧版去掉 `1.20.1-` 前缀 |
| Fabric | [Fabric Meta API](https://github.com/FabricMC/fabric-meta) `/v2/versions` | 将 `loader` 版本列表关联到所有 `intermediary` 游戏版本 |
| OptiFine | [BMCLAPI](https://bmclapidoc.bangbang93.com/) `/optifine/versionList` | `type_patch`，例如 `HD_U_I6`、`HD_U_I6_pre1` |
| LiteLoader | BMCLAPI 镜像的原始 `versions.json` | 合并 `artefacts` 与 `snapshots` 中的 `version` 字段 |
| Rift | [原项目 GitHub Releases](https://github.com/DimensionalDevelopment/Rift/releases) | 去掉标签的 `v` 前缀，仅包含带对应普通 JAR 的发布 |
| CleanroomLoader | [官方 Maven 元数据](https://maven.cleanroommc.com/com/cleanroommc/cleanroom/maven-metadata.xml) | Maven `version` 字段 |

Rift 只查询已归档原项目的 Minecraft 1.13 构建，不包含第三方 1.13.2 分支。
CleanroomLoader 清单只写入 Minecraft 1.12.2 的分组。

NeoForge 的一次逻辑获取会下载两份完整 XML，因为官方将 Minecraft 1.20.1 的构建单独放在
`net.neoforged:forge`，其余构建放在 `net.neoforged:neoforge`。两份全部下载并解析成功后
才统一更新缓存；任意一份失败时保留整个旧缓存，不使用 Prism 或按 Minecraft 版本发起查询。

NeoForge 按前缀规则分组：`20.2.*` 对应 `1.20.2`，`21.0.*` 对应 `1.21`，
`21.1.*` 对应 `1.21.1`；年号格式 `26.1.0.*` 对应 `26.1`，`26.1.2.*` 对应 `26.1.2`。
带 `+snapshot-N`、`+pre-N`、`+rc-N` 的版本按相应测试版分组，例如
`26.1.0.0-alpha.4+snapshot-1` 对应 `26.1-snapshot-1`。
`0.25w14craftmine.*` 对应 `25w14craftmine`。官方旧清单中未带 MC 前缀的 `47.1.*`
也归入 `1.20.1`。遇到无法识别的格式会报错，保留旧缓存。

## 下载与失败行为

清单与普通文件一样调用 `DownloadManager::download()`，不回退到 Qt Network。
内部辅助对象仅负责观察任务、每 250 ms 调用 `refreshTask()`、读取下载结果和管理临时目录。
同一加载器的在途获取会合并；结束后再次调用会重新获取完整清单。

下载失败、任务移除、读取失败或结构解析失败都会发出 `manifestFetchFailed`，保留原缓存。
解析前限制单个清单文件为 16 MiB。请求 30 秒未结束会通知超时，后续结果不再更新缓存；
这不会取消后端下载。临时目录保留到任务结束再删除，安装器销毁后也不会中途删除下载文件。
未结束的辅助对象由下载管理器持有，随管理器销毁而清理。

加载器清单保存的是版本号列表，未缓存完整安装元数据；加载器安装仍需另行实现。

## 离线测试

```sh
cmake -S tests/installer -B build/installer-tests
cmake --build build/installer-tests -j2
ctest --test-dir build/installer-tests --output-on-failure
```

清单测试使用内存下载后端。安装测试默认也不访问网络；仅显式启用的 aria2 集成检查使用本机网络。

加载器自动测试使用可执行的 Java 处理器夹具，覆盖现代 Forge/NeoForge、旧版 universal、内嵌依赖、
映射下载、错误包/路径、处理器失败、产物校验失败、Java 缺失，以及销毁安装器时终止处理器。
Linux 官方安装包集成检查已完成 NeoForge 21.1.172（Minecraft 1.21.1，Java 24）和
Forge 47.4.0（Minecraft 1.20.1，Java 17，参考 zlib），并通过 prepareLaunch。
另外 Minecraft 26.3 的 Forge 66.1.8 和 NeoForge 26.3.0.110 均在本机默认环境使用 Java 26 完成
安装处理及 prepareLaunch；未启动游戏或验证进入真实世界。
手动执行 `install_test officialLoader` 时需要显式设置 ZML_REAL_LOADER_METADATA（官方原版 JSON 路径）、
ZML_REAL_LOADER_VERSION 和 ZML_REAL_LOADER_JAVA；NeoForge 再设 ZML_REAL_LOADER_TYPE=neo。
该检查保留原版客户端和依赖，但省略与补丁无关的资源包，不会启动真实游戏或修改用户游戏目录。
