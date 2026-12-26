# 复制、备份与存档

需要分享整合包时，可从“复制、备份与存档”[导出 Modrinth 整合包](next-wave/08-pack-export.md)。更换整合包的游戏或加载器版本时，可用[跨版本迁移](next-wave/07-pack-migration.md)创建独立副本。

进入「首页」，选择游戏目录，双击目标实例，点击左下方「复制、备份与存档…」。没有选中实例时也能导入。请先关闭正在使用这些文件的游戏、其他启动器和同步工具。

## 如何选择

| 目的 | 入口 | 结果 |
| --- | --- | --- |
| 在不影响原存档的情况下试装模组 | 复制与迁移 → 复制实例 | 预览后新建独立实例。可变文件独立保存，复用已确认的共享资源。 |
| 试装新模组，日后只回滚模组和设置 | 配置版本历史 → 保存当前配置 | 保存版本要求、运行配置、模组和相关文件。可在任意两个版本间查看差异，回滚时保留当前存档和截图。 |
| 记录世界进度和实例文件，检查其他程序的改动 | 全量与存档快照 → 创建全量快照 | 生成独立文件清单。选中后点击「比较磁盘变化…」重新扫描实际文件。 |
| 换电脑或做异盘备份 | 复制与迁移 → 完整备份 | 生成含存档、截图和游戏选项的 ZML ZIP。请放在实例以外，优先存放到另一块磁盘。 |
| 导入或还原备份 | 打开 ZML / Prism ZIP 或恢复备份 | 导入时使用新名称。原位恢复只接受当前实例的快照或同名 ZML 完整备份。 |
| 迁移模组和配置，排除个人进度 | ZML 便携导出或导出 Prism ZIP | 两种导出都排除世界、截图和本机游戏选项。仅使用有权分发的文件。 |
| 只还原某一个世界 | 本地存档 → 快照，然后到全量与存档快照 → 预览恢复 | 输入新的存档文件夹名可以并存两个进度，其他世界保持原状。 |

## 配置版本历史

1. 打开「配置版本历史」，点击「保存当前配置…」，输入说明并保存 V1。安装、更新或禁用模组后再保存 V2、V3。仅在主动保存和回滚前生成记录，直接编辑文件后请自行保存一次。
2. 在表格选中 V1，在下方选择 V3 或「当前磁盘」，点击「查看差异…」。差异方向为所选版本到对比目标，可按字段或路径筛选。选中一行可看模组启用状态、版本、来源和完整 SHA-256。禁用模组会将 JAR 从启用目录移到禁用目录，列表显示旧路径删除和新路径增加。
3. 在差异窗口点击「预览回滚所选版本…」或从列表直接预览，核对文件清单再确认。回滚到 V1 后仍能切回 V3。回滚前的实际配置也会保存为新版本，标有「恢复前」。只查看和取消都不会生成新版本。

范围包括 `VersionSpec` 里的 Minecraft 版本和加载器、实例 `selectedJvm`、`useGraalVM`、`zml/jvmArgs.json`、模组和资源包、光影包、`config/`、`defaultconfigs/`、脚本、数据包、游戏选项、`zml/mods.json` 和 `zml/modpack.json` 等。模组从文件所在目录识别启用状态，从实际 JAR 读取可识别的版本和加载器。本地索引与文件大小、时间匹配且与实际清单无冲突时会补充项目和发行来源。未识别的 JAR 仍按文件内容保管。世界目录内的配置随世界保留。

选中小型文本配置时，详情区用「−」标记原文件中删除的行，用「+」标记目标文件中新增的行。逐行比较涵盖 `config/`、`defaultconfigs/`、`kubejs/config/` 的常见配置格式及游戏选项。仅处理每个文件不超过 16 KiB、256 行的 UTF-8 文本，一次最多检查 128 个变更、合计 1 MiB。其他文件仍可对比路径、大小和摘要。行差异仅在查看时计算。

## 全量与存档快照

全量快照每次独立扫描实例，记录配置版本的内容、世界、禁用的世界、截图、地图安装包缓存和其他模组在实例目录创建的数据，例如 `journeymap/`。比较磁盘变化时重新读取文件内容，即使外部修改保留了大小和修改时间，也能发现内容变化。预览清单会列出回到快照时将新增、替换和移除的文件。只想调整运行配置或模组时请选择「配置版本历史」。

不记录空目录、文件权限、共享资源库、启动器私有状态、顶层隐藏目录、客户端本体、日志、崩溃报告、临时文件、缓存及已识别的凭据。`zml/` 只纳入明确支持的字段及文件。保存单个世界时只记录该世界目录内的游戏数据。

## 本地存档

「本地存档」列出 `saves/<目录>/level.dat` 可用的世界，显示文件夹名、保存时间和纳入管理的文件大小。可打开目录、复制、重命名、导入或导出标准世界 ZIP。重命名只修改文件夹名，不编辑游戏中的 `LevelName`。导入支持包含 `level.dat` 的文件夹，以及根目录或唯一外层文件夹包含该文件的 ZIP。这里只检查文件布局，不解析世界内容或判断与游戏版本的兼容性。

「移出存档」需要确认。ZML 先创建可恢复的快照，再移出世界。出现未纳入备份的私密文件时会拒绝移出。用「全量与存档快照」把它恢复到原名或新名称。通过资源页安装的地图，其原始 ZIP 随移出操作单独保管在该快照的 `map-archive/` 中。恢复世界只还原游戏数据，不自动重建原始安装包关联。

## 外部实例与版本

- **Prism Launcher / MultiMC** 支持含 `mmc-pack.json` 格式 1 的实例目录及 ZIP。目录应恰有一个 `.minecraft/` 或 `minecraft/`。ZIP 可直接使用实例根或带一个外层文件夹。只迁移选定的游戏内容，忽略原启动器的账号、Java 路径、启动参数和命令。游戏目录规则及组件标识可参照 [Prism 的实例目录实现](https://github.com/PrismLauncher/PrismLauncher/blob/develop/launcher/minecraft/MinecraftInstance.cpp) 和 [MultiMC 组件表](https://github.com/MultiMC/meta-multimc/blob/master/index.json)。
- 支持原版或一个已明确指定版本的 Forge、NeoForge、Fabric、Quilt、LiteLoader。忽略由托管版本提供的 LWJGL 与 intermediary。遇到未知组件、多个加载器、未锁定版本或自定义 `patches`、`jarmods` 时停止。原版及加载器补装仍受[版本安装](GameInstaller.md)的版本范围限制。
- Prism 导出生成新的 `instance.cfg`、`mmc-pack.json` 和 `.minecraft/` 数据。禁用的 JAR 转为 `.jar.disabled`，迁入时反向转换。Prism 导出略过禁用的资源包和光影包。示例归档已经往返测试，尚未用第三方客户端实机验证。[Prism 的导入流程](https://github.com/PrismLauncher/PrismLauncher/blob/develop/launcher/InstanceImportTask.cpp)会识别 `instance.cfg`。
- **ZML** 的 ZIP 根目录包含 `zml-instance.json` 和 `game/` 下的文件。清单使用 `format=zml-instance`、`version=1`，记录备份或导出类型、实例名、时间、版本要求、每个文件的相对路径、字节数和 SHA-256。仅完整备份可原位恢复。Modrinth 与 CurseForge 整合包使用[独立的整合包入口](InstanceManagement.md)。
- 新实例统一发布到 `instances/<新名称>`。不会复制或改写 `versions/` 内的客户端 JSON 和 JAR。复制以版本目录运行的实例时，只迁移可识别的版本要求和游戏数据，自定义客户端补丁需要单独处理。已有版本实例拒绝切换版本或加载器。新实例只记录要求，在重新扫描时关联匹配的托管依赖。缺失的依赖走已有启动补装流程，OptiFine 仍需手动选择可信安装包。操作不会自动启动游戏或改变正版验证。

## 文件与隐私

复制与完整 ZIP 备份的范围包括 `mods`、`config`、`defaultconfigs`、`resourcepacks`、`shaderpacks`、`saves`、`screenshots`、`kubejs`、`scripts`、`datapacks`、`patchouli_books`、`texturepacks`、`options.txt`、`optionsof.txt`、`optionsshaders.txt`，以及 `zml` 中的禁用模组和禁用资源目录。禁用世界进入本地副本、全量快照和完整备份。未列出的顶层模组数据目录可以使用全量快照保管，换电脑时请单独备份。

本地副本与全量快照还包含 `zml/mods.json`、`zml/modpack.json` 和本机的地图安装包缓存。外部 ZIP 不携带这些本机记录。从 ZIP 恢复保留目标的 Java、GraalVM 开关和 JVM 参数。从本地配置版本或全量快照恢复会还原 Java、GraalVM 开关和 JVM 参数。两者都保留当前的账号选择和云绑定。复制、导出和迁移不携带这些启动设置、云绑定、日志、启动器账号文件及钥匙串。

ZML 跳过已知凭据文件、私钥、会话锁和可识别出密钥的文本配置。含敏感内容的 JVM 参数会阻止创建本地快照。请勿在快照说明或启动参数中写入凭据。第三方模组可能使用无法识别的格式保存隐私信息，世界及截图也可能包含玩家信息。本地快照和 ZIP 均未加密，分享之前请检查内容。

共享依赖继续使用游戏根的 `libraries` 和 `assets`。对已确认来自 `.modlib` 的模组 JAR、资源包、光影包和原始地图 ZIP，可复用硬链接。外部 ZIP 和 Prism 目录迁入时只复用同名、同大小、SHA-256 相同的库文件。存档、截图、配置和普通本地文件使用独立副本。不要原地编辑共享库文件。快照和实例仍然在同一台电脑上，磁盘损坏时需要另存的完整备份。

## 恢复与回退

1. 预览会分组列出将替换、移除和新增的文件。恢复实例会移除管理范围内只在目标存在的文件。若希望同时保留两个进度，可导入为新实例，或将世界恢复到新目录。
2. 确认时重新取得实例锁，复核来源和目标。同一实例的快照与恢复还通过跨进程写锁协调。若内容已变化、实例正运行、世界文件锁被占用，或名称与实例、版本或集合冲突，停止并提示原因。其他程序可能不遵守锁定约定，请勿同时替换文件或目录。
3. 在同一游戏根暂存并校验数据。新实例通过一次不覆盖的目录移动发布。替换时先创建「恢复前自动快照」，逐文件保留旧版本并再次核对其摘要，再移入新文件。发生写入错误时撤回已发布的文件、清空本次新建的空目录并放回原文件。回退也受阻时，保留暂存数据并提示位置。
4. 恢复后如需撤销，在「配置版本历史」或「全量与存档快照」选择对应的自动快照。跨文件更新无法保证断电时一次完成，请保留独立备份。

每次操作最多 20 万个数据文件、32 GiB 未压缩数据，ZML 清单上限 48 MiB。拒绝链接、越界路径、冲突文件名、加密条目和不匹配的清单。SHA-256 用于发现损坏，不能验证发布者身份。导入后游戏可能执行模组、脚本和数据包，请只导入可信来源。

## 快照结构和校验

- 本地快照库位于 `<游戏根>/zml/snapshots/`。实例相对路径的 SHA-256 用作历史目录名，避免同名版本和独立实例混用。是否托管由版本元数据决定。`[Managed]` 只是自动生成名称的约定。
- `objects/<摘要前两位>/<SHA-256>` 按内容保管独立文件。相同内容可跨实例、配置版本和全量快照复用。对象不与游戏文件或共享库硬链接，复用前验证长度、链接数和内容。没有自动清理策略，手动删除共享对象可能影响多个历史版本。
- 配置记录位于实例历史目录的 `versions/<序号>-<清单摘要>/zml-instance.json`。格式 `zml-local-snapshot` 版本 2。V1、V17、V33 等为完整基线，中间只按版本字段、运行字段和文件路径记录增删改，单次重建最多应用 15 份差异。二进制与文本文件都以内容摘要引用，未变化的 JAR 不会重复入库。清单记录父版本标识、重建后的状态摘要、时间、来源、说明和变更数量。
- 重建时校验目录中的清单摘要、父版本标识和每一步的状态摘要。损坏的版本及依赖它的增量记录不可用，下一份基线可单独读取。如果末尾记录损坏而目录标识仍有效，下次保存会保留损坏记录，以当前磁盘生成「重建基线」。这份基线的统计以空配置为起点。
- 全量快照在历史目录下以时间和清单摘要命名。每份清单都能直接读取，不依赖配置版本链。单世界快照沿用 `zml-instance` 版本 1 的 `game/` 文件布局，旧版实例快照仍能预览和恢复。外部 ZML ZIP 格式不变。

## 本地接口和验证

[InstanceLifecycle.hpp](../include/GameInstance/InstanceLifecycle.hpp) 提供后台同步 I/O，界面用 QtConcurrent 调用。传入实际游戏目录，已有锁的更新任务可以传入覆盖该目录的 `InstanceModLock::Ptr`。接口不负责云端传输、认证或下载。

1. 用 `createConfigurationVersion`、`createSnapshot` 或 `createWorldSnapshot` 获得快照路径。配置版本可由调用方标记为手动、恢复前、更新或同步来源。用 `configurationVersions` 读取配置历史，`snapshots` 读取全量和世界快照。
2. 调用 `compareSnapshots(game, from, to)` 获取结构化差异。省略 `to` 时与当前磁盘比较。两个历史版本须属于同一实例和同一范围。
3. 对来自外部的文件先在独立目录暂存。用 `previewCopy`、`previewImport`、`previewRestore` 或 `previewWorldRestore` 获得只读预览。经用户确认后将同一预览交给 `restore`。替换成功返回回退快照路径，创建或无变化返回空字符串。调用方在界面线程重新扫描实例和索引。

```sh
cmake -S tests/lifecycle -B build/instance-lifecycle-tests
cmake --build build/instance-lifecycle-tests -j2
ctest --test-dir build/instance-lifecycle-tests --output-on-failure
cmake -S tests/offline -B build/instance-lifecycle-offline
cmake --build build/instance-lifecycle-offline --target offline_test -j2
ctest --test-dir build/instance-lifecycle-offline -R 'offline_(instanceLifecycleUi|instanceManagement|managementInstallation|modpackImport|installedMods|windowControls)$' --output-on-failure
```

测试使用临时目录、模拟下载和 Qt 离屏界面，覆盖主窗口实例管理入口、配置 V1 → V2 → V3 → V1 → V3、外部直接写入、内容复用、基线截断、损坏链、兼容旧快照、隐私排除、恢复确认、取消、同名冲突、世界文件锁、损坏 ZIP 和写入失败回退。不使用真实账号或玩家存档。
