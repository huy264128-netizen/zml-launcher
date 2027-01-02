# 复制、备份与存档

需要分享整合包时，可从“复制、备份与存档”[导出 Modrinth 整合包](next-wave/08-pack-export.md)。更换整合包的游戏或加载器版本时，可用[跨版本迁移](next-wave/07-pack-migration.md)创建独立副本。

进入「首页」，选择游戏目录，双击目标实例，打开右侧「复制、备份与存档」标签。没有选中实例时，也可从「导入整合包」新建实例。请先关闭正在使用这些文件的游戏、其他启动器和同步工具。

## 如何选择

| 目的 | 入口 | 结果 |
| --- | --- | --- |
| 在不影响原存档的情况下试装模组 | 复制与迁移 → 复制实例 | 预览后新建独立实例。可变文件独立保存，复用已确认的共享资源。 |
| 试装新模组，日后只回滚模组和设置 | 配置时间线 → 创建修订版 | 保存版本要求、运行配置、模组和相关文件。可在任意两个修订版间查看差异，回滚时保留当前存档和截图。 |
| 记录世界进度和实例文件，检查其他程序的改动 | 实例与世界快照 → 创建实例快照 | 生成独立文件清单。选中后点击「与当前文件比较…」重新扫描实际文件。 |
| 换电脑或做异盘备份 | 复制与迁移 → 保存完整备份 | 生成含存档、截图和游戏选项的 ZML ZIP。请放在实例以外，优先存放到另一块磁盘。 |
| 导入或还原备份 | 「导入整合包」或「复制与迁移 → 恢复完整备份」 | 导入时使用新名称。原位恢复只接受当前实例的快照或同名 ZML 完整备份。 |
| 迁移模组和配置，排除个人进度 | 复制与迁移 → 导出 ZML 便携包或导出 Prism ZIP | 两种导出都排除世界、截图和本机游戏选项。仅使用有权分发的文件。 |
| 只还原某一个世界 | 本地存档 → 创建世界快照，然后到实例与世界快照 → 预览恢复快照 | 输入新的存档文件夹名可以并存两个进度，其他世界保持原状。 |

## 配置时间线

1. 打开「配置时间线」，点击「创建修订版…」，输入说明并保存 V1。安装、更新或禁用模组后再保存 V2、V3。回滚前会自动保存当前配置。还可设置[实例自动化](next-wave/05-instance-automation.md)，在指定操作前创建修订版。直接编辑文件后请自行保存一次。
2. 在表格选中 V1，在下方选择 V3 或「当前配置」，点击「查看差异…」。差异方向为所选修订版到对比目标，可按字段或路径筛选。选中一行可看模组启用状态、版本、来源和完整 SHA-256。禁用模组会将 JAR 从启用目录移到禁用目录，列表显示旧路径删除和新路径增加。
3. 在差异窗口点击「预览回滚到所选修订版…」，或在列表点击「预览回滚配置…」，核对文件清单再确认。回滚到 V1 后仍能切回 V3。回滚前的实际配置也会保存为新修订版，标有「恢复前」。只查看和取消都不会生成新修订版。

范围包括 `VersionSpec` 里的 Minecraft 版本和加载器、实例 `selectedJvm`、`useGraalVM`、`zml/jvmArgs.json`、模组和资源包、光影包、`config/`、`defaultconfigs/`、脚本、数据包、游戏选项、`zml/mods.json` 和 `zml/modpack.json` 等。模组从文件所在目录识别启用状态，从实际 JAR 读取可识别的版本和加载器。本地索引与文件大小、时间匹配且与实际清单无冲突时会补充项目和发行来源。未识别的 JAR 仍按文件内容保管。世界目录内的配置随世界保留。

选中小型文本配置时，详情区用「−」标记原文件中删除的行，用「+」标记目标文件中新增的行。逐行比较涵盖 `config/`、`defaultconfigs/`、`kubejs/config/` 的常见配置格式及游戏选项。仅处理每个文件不超过 16 KiB、256 行的 UTF-8 文本，一次最多检查 128 个变更、合计 1 MiB。其他文件仍可对比路径、大小和摘要。行差异仅在查看时计算。

## 实例与世界快照

实例快照每次独立扫描实例，记录配置修订版的内容、世界、禁用的世界、截图、地图安装包缓存和其他模组在实例目录创建的数据，例如 `journeymap/`。与当前文件比较时会重新读取文件内容，即使外部修改保留了大小和修改时间，也能发现内容变化。预览清单会列出回到快照时将新增、替换和移除的文件。只想调整运行配置或模组时请选择「配置时间线」。

不记录空目录、文件权限、共享资源库、启动器私有状态、顶层隐藏目录、客户端本体、日志、崩溃报告、临时文件、缓存及已识别的凭据。`zml/` 只纳入明确支持的字段及文件。保存单个世界时只记录该世界目录内的游戏数据。

## 本地存档

「本地存档」列出 `saves/<目录>/level.dat` 可用的世界，显示文件夹名、保存时间和纳入管理的文件大小。可打开目录、复制、重命名、导入或导出标准世界 ZIP。重命名只修改文件夹名，不编辑游戏中的 `LevelName`。导入支持包含 `level.dat` 的文件夹，以及根目录或唯一外层文件夹包含该文件的 ZIP。这里只检查文件布局，不解析世界内容或判断与游戏版本的兼容性。

「移出存档」需要确认。ZML 先创建可恢复的快照，再移出世界。出现未纳入备份的私密文件时会拒绝移出。用「实例与世界快照」把它恢复到原名或新名称。通过资源页安装的地图，其原始 ZIP 随移出操作单独保管在该快照的 `map-archive/` 中。恢复世界只还原游戏数据，不自动重建原始安装包关联。

## 外部实例与版本

点击「导入整合包」，直接选择 Prism / MultiMC 或 ZML 的 ZIP。已解压的 Prism / MultiMC 实例请选择实例目录中的 `mmc-pack.json`。输入新实例名称后核对文件预览，再确认导入。该入口也识别 Modrinth 和 CurseForge 整合包，详见[实例管理](InstanceManagement.md)。

- **Prism Launcher / MultiMC** 支持含 `mmc-pack.json` 格式 1 的实例目录及 ZIP。游戏数据放在 `.minecraft/` 或 `minecraft/`，二者只能有一个。只有自定义组件且没有游戏数据时可省略游戏目录。ZIP 可直接使用实例根或带一个外层文件夹。忽略原启动器的账号、Java 路径和启动前后命令。游戏目录规则及组件标识可参照 [Prism 的实例目录实现](https://github.com/PrismLauncher/PrismLauncher/blob/develop/launcher/minecraft/MinecraftInstance.cpp) 和 [MultiMC 组件表](https://github.com/MultiMC/meta-multimc/blob/master/index.json)。
- 新建实例时读取与 `mmc-pack.json` 同级的 `instance.cfg`。`OverrideJavaArgs=true` 时导入 `JvmArgs`，保留带空格的参数和成组选项。`OverrideMemory=true` 时将 `MinMemAlloc`、`MaxMemAlloc`（MiB）转换为 `-Xms`、`-Xmx`。上下限写反时自动交换，仅填写一项时仅导入该项。内存设置优先于手写的同类选项。未开启的设置不导入，也不读取 Prism 全局设置。
- 导入结果写入各实例的 `zml/jvmArgs.json`，可在实例启动设置中修改。共享 MMC 版本的实例各自保存参数。已有实例不会自动更新。参数中的外部路径不会重定位，Java agent 等选项可能执行代码，请只导入可信来源。
- 支持原版或一个已明确指定版本的 Forge、NeoForge、Fabric、Quilt、LiteLoader。忽略由托管版本提供的 LWJGL 与 intermediary。普通包按 VersionSpec 创建独立实例。多个加载器、未锁定的基础版本和无法识别的组件会在预览时被拒绝。原版及加载器补装仍受[版本安装](GameInstaller.md)的版本范围限制。
- **共享自定义版本**默认将可表达的运行时安装到 `versions/[MMC]<SHA-256>/`，游戏数据单独保存到 `instances/<新名称>/`。导入时在发布锁内复核预览来源、已有版本配置和随包依赖。相同运行时可共享，重名但内容不符时拒绝覆盖。保存时直接修改或替换客户端 JAR 的组件仍使用版本绑定实例，已有实例不自动迁移。
- 启动独立实例时，若已匹配共享 MMC 版本，但客户端、库、资源索引或日志配置中有带下载地址的文件缺失，启动器会按该版本清单补装并校验依赖，成功后继续启动。若仅缺少资源对象或已有文件损坏，可在「启动诊断」中选择「修复游戏文件」。共享 MMC 版本清单或包内本地库丢失时，需要重新导入原包。
- 增量补丁要求先安装匹配的普通托管基础版本，基础版本不能带额外的局部库、Java 覆盖或排除列表。在基础组件后按清单声明 `patches/<uid>.json`。完整替换以 `patches/net.minecraft.json` 为入口，要求所有组件都有补丁，按 `order` 稳定排序并在同序时保留清单顺序。完整组件提供客户端、资源索引、依赖和游戏参数，无需再叠加普通 Forge 或 LWJGL 2。依赖按组名、构件名与分类器替换，记录被替代的旧坐标。不能无损合并的重复平台规则会被拒绝。
- 完整组件支持有固定大小和 SHA-1 的受支持 HTTPS 来源、平台规则和 native 分类器。可映射 `compatibleJavaMajors`、指定的模块开放参数、UTF-8 编码及系统类加载器。导入不会执行命令或自动启动，缺失的远程依赖可通过版本修复获取。只在目标文件系统实测区分大小写时保留 `config/` 下仅大小写不同的路径。
- 支持补丁入口 `mainClass`、`+tweakers`、`libraries` / `+libraries`、单个本地 `mainJar`、`jarMods` 及旧式 `+jarMods`。本地库使用 `"MMC-hint": "local"` 和 Maven 坐标，按 `MMC-filename` 或坐标默认文件名从包根的 `libraries/` 取文件。普通局部库写入[版本局部依赖目录](Version.md#版本局部依赖)并启用覆盖。客户端替换写为实例自己的 JAR。JAR 补丁取自包根的 `jarmods/`，后声明的条目优先，合并时去掉原客户端的 META-INF。没有客户端改动时沿用父版本客户端。格式参照 Prism 的[组件解析](https://github.com/PrismLauncher/PrismLauncher/blob/develop/launcher/minecraft/OneSixVersionFormat.cpp)和[本地依赖定位](https://github.com/PrismLauncher/PrismLauncher/blob/develop/launcher/minecraft/Library.cpp)。
- 组件补丁的 `+jvmArgs` 写入当前版本 `zml/version.json` 的 `jvmArgsOverride`，由使用该版本的实例共享。此字段在补丁导入时只接受受支持的模块访问、编码及类加载器选项，不接受 Java agent、未声明的库文件或未知的补丁字段。自定义入口、模组和补丁会在游戏启动时执行，请只导入可信包。复制、快照、同步清单和 ZML 便携导出保存版本引用，不附带共享运行时。迁移到另一台机器时请保留并导入原包。无法表示共享 MMC 身份的 Prism 和 mrpack 导出会拒绝转换。
- Prism 导出生成新的 `instance.cfg`、`mmc-pack.json` 和 `.minecraft/` 数据。禁用的 JAR 转为 `.jar.disabled`，迁入时反向转换。Prism 导出略过禁用的资源包和光影包。示例归档已经往返测试，尚未用第三方客户端实机验证。[Prism 的导入流程](https://github.com/PrismLauncher/PrismLauncher/blob/develop/launcher/InstanceImportTask.cpp)会识别 `instance.cfg`。
- **ZML** 的 ZIP 根目录包含 `zml-instance.json` 和 `game/` 下的文件。清单使用 `format=zml-instance`、`version=1`，记录备份或导出类型、实例名、时间、版本要求、每个文件的相对路径、字节数和 SHA-256。仅完整备份可原位恢复。Modrinth 与 CurseForge 整合包使用[独立的整合包入口](InstanceManagement.md)。
- 普通导入和复制发布到 `instances/<新名称>`，保留已有版本的 JSON 和 JAR。复制以版本目录运行的实例时，只迁移可识别的版本要求和游戏数据，自定义客户端补丁需要单独处理。已有版本绑定实例拒绝切换版本或加载器。新实例只记录要求，在重新扫描时关联匹配的托管依赖。普通版本缺失的依赖走已有启动补装流程，OptiFine 仍需手动选择可信安装包。操作不会自动启动游戏或改变正版验证。

## 文件与隐私

复制与完整 ZIP 备份的范围包括 `mods`、`config`、`defaultconfigs`、`resourcepacks`、`shaderpacks`、`saves`、`screenshots`、`kubejs`、`scripts`、`datapacks`、`patchouli_books`、`texturepacks`、`options.txt`、`optionsof.txt`、`optionsshaders.txt`，以及 `zml` 中的禁用模组和禁用资源目录。禁用世界进入本地副本、实例快照和完整备份。未列出的顶层模组数据目录可以使用实例快照保管，换电脑时请单独备份。

本地副本与实例快照还包含 `zml/mods.json`、`zml/modpack.json` 和本机的地图安装包缓存。外部 ZIP 不携带这些本机记录。从 ZIP 恢复保留目标的 Java、GraalVM 开关和 JVM 参数。从本地配置修订版或实例快照恢复会还原 Java、GraalVM 开关和 JVM 参数。两者都保留当前的账号选择和云绑定。复制和导出不携带这些启动设置、云绑定、日志、启动器账号文件及钥匙串。

ZML 跳过已知凭据文件、私钥、会话锁和可识别出密钥的文本配置。含敏感内容的 JVM 参数会阻止创建本地快照。请勿在快照说明或启动参数中写入凭据。第三方模组可能使用无法识别的格式保存隐私信息，世界及截图也可能包含玩家信息。本地快照和 ZIP 均未加密，分享之前请检查内容。

共享依赖继续使用游戏根的 `libraries` 和 `assets`。对已确认来自 `.modlib` 的模组 JAR、资源包、光影包和原始地图 ZIP，可复用硬链接。外部 ZIP 和 Prism 目录迁入时只复用同名、同大小、SHA-256 相同的库文件。存档、截图、配置和普通本地文件使用独立副本。不要原地编辑共享资源库文件。快照和实例仍然在同一台电脑上，磁盘损坏时需要另存的完整备份。

## 恢复与回退

1. 预览会分组列出将替换、移除和新增的文件。恢复实例会移除管理范围内只在目标存在的文件。若希望同时保留两个进度，可导入为新实例，或将世界恢复到新目录。
2. 确认时重新取得实例锁，复核来源和目标。同一实例的快照与恢复还通过跨进程写锁协调。若内容已变化、实例正运行、世界文件锁被占用，或名称与实例、版本或集合冲突，停止并提示原因。其他程序可能不遵守锁定约定，请勿同时替换文件或目录。
3. 在同一游戏根暂存并校验数据。新实例通过一次不覆盖的目录移动发布。替换时先创建「恢复前自动快照」，逐文件保留旧版本并再次核对其摘要，再移入新文件。发生写入错误时撤回已发布的文件、清空本次新建的空目录并放回原文件。回退也受阻时，保留暂存数据并提示位置。
4. 恢复后如需撤销，在「配置时间线」或「实例与世界快照」选择恢复前保存的修订版或快照。跨文件更新无法保证断电时一次完成，请保留独立备份。

每次操作最多 20 万个数据文件、32 GiB 未压缩数据，ZML 清单上限 48 MiB。拒绝链接、越界路径、冲突文件名、加密条目和不匹配的清单。SHA-256 用于发现损坏，不能验证发布者身份。导入后游戏可能执行模组、脚本和数据包，请只导入可信来源。

## 快照结构和校验

- 本地快照库位于 `<游戏根>/zml/snapshots/`。实例相对路径的 SHA-256 用作历史目录名，避免同名版本和独立实例混用。是否托管由版本元数据决定。`[Managed]` 只是自动生成名称的约定。
- `objects/<摘要前两位>/<SHA-256>` 按内容保管独立文件。相同内容可跨实例、配置修订版和实例快照复用。对象不与游戏文件或共享资源库硬链接，复用前验证长度、链接数和内容。没有自动清理策略，手动删除共享对象可能影响多个历史版本。
- 配置记录位于实例历史目录的 `versions/<序号>-<清单摘要>/zml-instance.json`。格式 `zml-local-snapshot` 版本 2。V1、V17、V33 等为完整基线，中间只按版本字段、运行字段和文件路径记录增删改，单次重建最多应用 15 份差异。二进制与文本文件都以内容摘要引用，未变化的 JAR 不会重复入库。清单记录父修订版标识、重建后的状态摘要、时间、来源、说明和变更数量。
- 重建时校验目录中的清单摘要、父修订版标识和每一步的状态摘要。损坏的修订版及依赖它的增量记录不可用，下一份基线可单独读取。如果末尾记录损坏而目录标识仍有效，下次保存会保留损坏记录，以当前磁盘生成「重建基线」。这份基线的统计以空配置为起点。
- 实例快照在历史目录下以时间和清单摘要命名。每份清单都能直接读取，不依赖配置修订链。世界快照沿用 `zml-instance` 版本 1 的 `game/` 文件布局，旧版实例快照仍能预览和恢复。外部 ZML ZIP 格式不变。

## 本地接口和验证

[InstanceLifecycle.hpp](../include/GameInstance/InstanceLifecycle.hpp) 提供后台同步 I/O，界面用 QtConcurrent 调用。传入实际游戏目录，已有锁的更新任务可以传入覆盖该目录的 `InstanceModLock::Ptr`。接口不负责云端传输、认证或下载。

1. 用 `createConfigurationVersion`、`createSnapshot` 或 `createWorldSnapshot` 获得快照路径。配置修订版可由调用方标记为手动、恢复前、更新或同步来源。用 `configurationVersions` 读取配置时间线，`snapshots` 读取实例快照和世界快照。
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
