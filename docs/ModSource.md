# Mod 来源与依赖解析

已定义 [ModSource](../include/ModSource/ModSource.hpp) 和
[ModInfo](../include/ModSource/ModInfo.hpp) 的查询契约，并实现本地
[ModLibrary](../include/ModLibrary/ModLibrary.hpp)。当前已接入
[Modrinth](../include/ModSource/ModrinthSource.hpp)（默认跟随[镜像源设置](LauncherSettings.md#镜像源)，显式指定 `ModrinthMirror` 时使用指定的 API 端点）。
启动器的「资源下载」标签通过选择目标实例自动确定 Minecraft 版本、加载器和安装目录，再通过来源下拉框选择 Modrinth 或 [CurseForge](../include/ModSource/CurseForgeSource.hpp) 搜索模组。选择版本后可查看文件、
哈希和直接依赖。版本列表显示发布渠道，版本翻页复用当前查询的项目和版本响应。
对于已配置 Fabric、Quilt、Forge 或 NeoForge 的实例，选择兼容版本后可直接安装到当前所选实例。

`ModFilter::kind` 和 `ModSummary::kind` 默认表示模组。资源包、光影包、数据包、地图和整合包共用查询与文件描述。只有模组依据所选实例的加载器筛选依赖。[整合包搜索](Resources.md#搜索整合包)使用单独指定的版本和加载器，下载校验后交给首页导入新实例。资源 ZIP 使用单独的安装流程，详见[资源下载与管理](Resources.md)。

`CurseForgeSource` 支持[官方 REST API](https://docs.curseforge.com/rest-api/) 和 MCIM，保留项目 ID 和文件 ID。精确查询和 `pinnedFiles()` 会核对来源及作者的分发设置。整合包按每批最多 50 个文件查询 `POST /v1/mods/files` 和 `POST /v1/mods`，校验项目与文件的对应关系。没有会话密钥时跳过官方查询，镜像请求不携带密钥。只接受来源提供的可用客户端直链，通过分发与文件检查后才在传输层选址。

对已有模组使用[更新入口](ModUpdates.md)时，预览会把同一实例内保留和更新的已识别模组一起纳入依赖检查。所选更新和新增前置按实例一起应用，并保留最近一次变更供撤销。

## 两个查询

| 调用 | 结果 |
| --- | --- |
| `search(query)` | 一页项目摘要。列表可直接显示名称、简介和图标，点击后用摘要中的 `ref` 查询详情。 |
| `getModInfo(query)`，仅指定项目 | 项目详情和一页候选发布版本，可按 Minecraft 版本和加载器筛选。 |
| `getModInfo(query)`，指定发布版本 | 取回恰好一个发布版本及其所属项目。适用于固定版本的前置或已记录的安装项。 |

来源负责把平台数据转成值快照。调用方按 `sourceId` 路由请求。
项目查询可从实例的 `VersionSpec` 提取筛选条件。翻页时复用同一来源和查询条件，
原样传回 `nextCursor`。精确查询不带筛选或游标，指定的发布版本不存在时返回
`NotFound`。已有项目在筛选后没有候选时返回成功和空列表。

## ModInfo 的边界

- 项目保存展示资料。项目 ID、发布 ID 和加载器读取的 Mod ID 各有用途，不能靠名称跨来源合并项目。
- 发布版本保存 Minecraft 兼容范围、加载器、发布渠道、时间、文件列表和直接依赖。
  展示版本号可能重复，精确引用使用平台发布 ID。
- 一个文件可以有多个等价下载地址。一个版本也可以有多个不同文件，如主 JAR 和源码包。
  将不同文件混入同一组下载地址会让下载器拿到错误内容。没有直链时可以展示项目页。
- 一条依赖记录关系类型和目标引用。目标可以只指定项目，也可以固定发布版本。
  只有文件名的必需依赖需要人工确认。未知依赖数据与明确声明的空列表分开处理。

这种结构可以表达 [Modrinth 的版本与文件](https://docs.modrinth.com/api/operations/getprojectversions/)
和 [CurseForge 的文件依赖](https://docs.curseforge.com/rest-api/)。来源可以在一次查询内合并多个
平台请求，避免界面依赖某个平台的请求顺序。

## 一次安装怎样形成依赖图

1. 从用户指定的 Mod 开始，用队列按层展开直接依赖。同一层先按 `(sourceId, projectId)`
   汇总约束，再给尚未选版的项目选定一个发布版本。用户选中的可选依赖和必需依赖一起展开，
   内嵌依赖不单独安装。
2. 先按实例的 Minecraft 版本、加载器和已知依赖约束筛选候选。优先复用实例中已有的版本，
   其次复用库中能校验的版本，同一优先级按发布时间选最新。没有候选就标记为
   `Unresolved`，保留原因和依赖路径。
3. 每个分支内只展开同一项目一次，保留指向它的上游关系。深层固定要求可以触发重新选版。
   解析器同时核对候选与保留文件的清单。对于唯一匹配到的运行时 ID，按版本范围检查必需项与硬冲突。
   冲突时用队列从两侧收窄候选，优先尝试有支持的端点。仍有冲突时，分别改选前置或上游并重建该分支，
   不继承已移除版本的依赖。手动指定的发布保持固定。最多搜索 256 个分支，达到上限会提示尚未确认可行组合。
4. 解算成功后为每个版本选定安装文件，按哈希检查实例与本地库，生成缺失文件的下载列表。
   必需依赖未解或缺少可安装文件时，计划不可执行。

例如 A 1.0 要求 B 和 C，B 要求 D 的任意兼容版本，C 固定要求 D 2.0。
解析器收集指向 D 的两条边，在当前实例里验证 D 2.0 的兼容性。
如果满足，安装计划只包含一份 D 2.0。若 B 也固定要求 D 1.0，
冲突报告应保留 `A → B → D 1.0` 和 `A → C → D 2.0` 两条路径。

| 职责 | 负责的决策 |
| --- | --- |
| 来源 | 查询单个项目或版本，保留平台实际声明的关系。 |
| 依赖解析器 | 结合实例、已安装版本和用户选择，展开必需依赖、合并约束、检查不兼容项。可选依赖由用户选择，内嵌依赖避免重复安装。遇到环保留边并停止重复展开。 |
| 安装计划 | 固定选定版本、文件与预期摘要，提供必需项和可选项供界面预览。 |
| 安装器 | 按计划调用 `ModLibrary`，缺文件时用 `DownloadManager` 下载到暂存目录，校验通过后入库并链接到实例。 |
| ModLibrary | 管理游戏根目录下的 `.modlib`，负责校验、入库、硬链接、引用查询和回收。 |

依赖图描述这次选择的约束。互相依赖的 JAR 可以一起安装，下载器也可以并行下载已选文件。
应把来源返回的 URL 当作本次下载线索，持久化时优先记录来源、项目、发布版本和文件摘要。

### 异步清单探测

[probeModAsync](../include/ModLibrary/ModProbe.hpp) 接收 `ModFile` 和 `ModHashIndex` 值快照，
返回 `QFuture<ModProbeResult>`。结果包含清单、整个 JAR 的字节数和是否命中本地文件。
资源下载页已在工作线程内运行解算器，直接调用相同的同步实现 `probeMod`，复用该线程的网络管理器。
安装和更新预览先按摘要检查实例、禁用目录及共享库里的 JAR，再查应用缓存，最后才请求 CDN。平台发布列表和分发许可仍由来源接口查询。

缓存位于 Qt 的 `QStandardPaths::CacheLocation/mod-manifests/v1/`，同一个应用用户的各实例可以复用。
键按 SHA-512、SHA-256、SHA-1 的优先顺序选择首个有效摘要。没有有效摘要的文件只参与本次探测。
原子写入的 CBOR 记录包含摘要键、JAR 大小和已成功解析的顶层清单，带有防损坏校验和，不保存请求地址或授权信息。
单条最多 4 MiB，定期按写入时间清理至 64 MiB。缓存缺失、损坏或已知文件大小不符时重新探测，写入失败不影响本次预览。
删除此缓存只会使后续解析重新请求缺少的清单。

远程探测使用 DownloadManager 的限量分段读取。大小未知时先请求 `bytes=0-0`，
读取 `Content-Range` 中的总长度。随后读取末尾、补齐中央目录，根据本地头中的文件名长度和扩展长度定位压缩数据。
支持普通单卷 ZIP 的 Store 和 Deflate，解压使用 zlib。每个地址最多读取 8 MiB，单份清单解压后最多 2 MiB。
范围、大小、ETag 前后一致性和条目 CRC32 都需要通过检查。实际安装仍需完整文件摘要校验，下载后还会复核预览清单。

分段读取不支持 ZIP64。未取得清单、无法判定的版本表达式、缺少唯一提供者会列入未核实信息。
不会根据运行时 ID 猜测平台项目或自动安装清单独有的未知项目。首次选版可以退回平台信息，
已知冲突后自动改选的文件无法读取清单时不能据此确认修复。[模组更新](ModUpdates.md)复用同一套清单检查、双向传播和分支搜索。

### GUI 确认

安装入口使用布尔选项 `confirmModDependencies`，默认开启。开启时，如果计划需要新增前置 Mod，
或发现可选依赖，GUI 在执行前显示依赖计划，允许用户确认、取消及勾选可选依赖。
「下载模组依赖」按卡片列出主模组、必需前置和可选依赖。主模组和必需前置保持勾选，可选依赖默认不选。
未固定版本的前置可以从下拉框选择兼容发布。更改版本或勾选项后，点「重新检查依赖」核对新的文件清单，
包括要启用的已有文件、保留的禁用文件、移除的旧版本和跳过项。点「确认安装」才会执行。

关闭时，用户发起安装后可直接执行有效计划，自动处理必需依赖并跳过未选的可选依赖。
未解的必需依赖、冲突和缺少可安装文件等错误始终显示并阻止执行。
安装逐项执行，中途失败会保留已经完成的文件，并显示完成数量和失败原因。
替换旧版本前检查原文件身份。同名替换在目标目录内暂存旧文件，校验失败时还原。
涉及[已禁用文件](InstalledMods.md)的计划仍会请求确认。已禁用文件不能直接满足前置依赖，只有选中兼容发布且哈希吻合，才会列入重新启用项。

## 共享 Mod 库

`DotMinecraft::modLibrary()` 按游戏根目录构造组件。所有文件操作同步执行，应在后台使用目录和元数据的值快照。

```text
.minecraft/
├── .modlib/modrinth--<SHA-256>--example.jar
├── instances/A/mods/example.jar
└── versions/B/mods/example.jar
```

这里三个路径共享同一份内容。库文件名是安装和卸载使用的条目键。中间的 SHA-256 由来源、项目和发布 ID、
首个下载地址的主机、端口和路径以及原文件名生成。存在发布 ID 时忽略临时签名参数，
缺少发布 ID 时将查询参数也纳入摘要。来源需稳定排列主地址。文件内容用来源提供的
大小和哈希另行校验，缺少哈希时仅检查文件非空和已知大小。

1. 调用 `library.install(ref, file, QDir(instance.directory.filePath("mods")))`。
   命中时直接创建原名硬链接。已有相同链接返回 `AlreadyLinked`，同名不同文件返回错误。
2. 收到 `NeedsDownload` 后，下载到独立暂存文件，使用同一份参数和第四个参数
   `downloadedPath` 重试。组件先在库内暂存独立副本，校验成功后发布并创建目标链接。
   调用方负责清理下载暂存文件。跨卷链接失败会报错，首次入库时回收尚未使用的新条目。
3. 成功后保存 `InstallResult::entryName`。调用 `uninstall(entryName, targetDirectory)`
   时先检查文件身份。移除目标后，系统链接数为 1 表示只剩库路径，可以回收。
4. `referenceCount(entryName)` 随时读取系统硬链接数并减一。用户手动删除或增加的硬链接也计入。
   删除实例目录后可调用 `collectUnused()` 回收符合索引命名规则且没有外部链接的文件。

同一个库的操作通过 `QLockFile` 串行执行。共享 JAR 应视为只读，原地写入会影响每个实例。
更新应使用新的库条目并替换目标链接。组件不会自行发起网络请求或周期性扫描。

## 按文件内容查找 Mod

每个 `DotMinecraft` 持有一个 [ModHashIndex](../include/ModLibrary/ModHashIndex.hpp)。
启动时恢复游戏目录、打开目录或重新发现实例后，`AppContext::initializeInstances()`
会在后台扫描以下位置的直接子文件。

- 游戏根目录下的 `.modlib/` 和 `mods/`
- 已识别的独立实例和版本绑定实例各自的 `mods/` 和 `zml/disabled-mods/`

根目录的 `mods/` 仅供查找，游戏仍在各自实例目录运行。扫描不创建目录，跳过空文件、
符号链接、目录联接、`.lock` 和 `*.aria2`，不按扩展名判断文件是否可加载。
扫描时一次读取计算 SHA-512、SHA-256、SHA-1 和 MD5。经系统确认属于同一个文件的硬链接
共享摘要，内容相同的独立副本也会出现在查询结果里。只有操作系统的硬链接数用于回收。

```cpp
// 在后台查询。界面线程可先用 QFutureWatcher<void> 监听 index.ready()。
const auto &index = directory.modHashIndex;
const auto paths = index.find(file.hashes.value("sha512"));
const auto libraryFiles = paths.libraryFiles; // 库内绝对路径
const auto modFiles = paths.modFiles;         // mods 下的绝对路径
const auto disabled = paths.disabledFiles;   // 已禁用文件的绝对路径
if (!modFiles.isEmpty()) {
    const auto hashes = index.hashes(modFiles.first()); // 与 ModFile::hashes 格式相同
}
```

`find()` 接受大小写不限的十六进制内容摘要，和库文件名中的来源摘要分开使用。
两种查询都会等待当前扫描完成。索引只驻留内存，同一目录的副本共享扫描结果。
通过 `directory.modLibrary()` 安装、卸载或回收会同步更新扫描范围内的路径。
安装入口会验证目标实例及库中命中的文件。符合库命名且原文件名相同的条目可直接硬链接。
其他库文件会经过校验，发布为符合当前命名的库条目。只有缺失的文件进入下载队列。
外部增删、改名或替换文件后可调用 `directory.modHashIndex.rebuild()` 重扫已知目录。
如果实例列表也发生了变化，调用 `context.initializeInstances(directory)` 重新发现实例。

## 本地测试

本地测试使用临时目录，在仓库根目录运行以下命令。

```sh
cmake -S tests/modlibrary -B build/modlibrary-tests
cmake --build build/modlibrary-tests -j2
ctest --test-dir build/modlibrary-tests --output-on-failure
# 可选联网验证
build/modlibrary-tests/modinstall_test --live
cmake -S tests/offline -B build/offline-tests
cmake --build build/offline-tests -j2
ctest --test-dir build/offline-tests -R offline_modHashIndex --output-on-failure
```
