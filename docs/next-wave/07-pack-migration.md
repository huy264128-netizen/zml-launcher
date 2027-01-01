# 整合包跨版本迁移

在首页双击选择原来的独立实例，打开右侧「跨版本迁移」标签，选择来源、目标包和新实例名。使用本地 Modrinth 文件时点击「预览迁移」，使用 CurseForge 时先点击「检查并下载…」。核对「迁移概览」和「文件变更」后，点击「创建新实例…」。默认复制存档。迁移会创建独立实例，原实例、分组和启动选择保持不变。新实例采用目标包的 Minecraft 和加载器版本，创建后不会自动启动。新实例会立即出现在左侧列表中。需要撤销时，请在点击「完成」、切换实例或更换游戏目录前，点「撤销本次迁移…」。

## 服务调用顺序

1. 从当前真实实例构建 `PackMigration::Request{root, instance.directory, current, newName, copySaves}`。`root` 和实例目录都用绝对路径。独立实例取 `requiredVersion`，版本绑定实例取 `usingVersion->spec`。只接受 `instances/<名称>` 或非托管的 `versions/<名称>`。
2. 在后台调用 `planModrinth(request, localArchive, cancel)`，或传入下文的 `planResolved(request, resolved, cancel)`。`Cancellation` 是共享的原子布尔量。结果为 `std::expected<Plan, QString>`。预览不联网、不安装、不建快照。Modrinth 预览把目标覆盖文件保管在临时目录，确认时不会重新打开用户此后替换的归档。
3. `preview(plan)` 提供 `request.current`、`target`、`dependencies`、`files`、`warnings`、`blockers`、`downloadBytes`、`copyBytes` 和 `saveFiles`。文件摘要列对应原包和目标包，均截取前 12 位。它们不代表本地修改后的摘要。下载量只计包内可能需要下载的文件，不含托管环境。必须让用户先核对计划，且 `executable(plan)` 为真才能确认。
4. 在 `DownloadManager` 所在线程创建 `Operation(downloads, rootSnapshot, parent)`，先连接 `progress(QString)`、`taskAdded(DownloadTaskPtr)`、`succeeded(Outcome)` 和 `failed(QString)`，再 `start(plan)`。一次操作只启动一次，取消调用 `cancel()`。下载管理器和 `AppContext` 的生命周期要覆盖操作。保留操作对象直到返回，重试新建对象并重新预览。
5. `Outcome` 提供新实例目录、配置修订版路径、实际托管目录名、是否复用、所需 Java 主版本、检查警告和 `undo` 令牌。用户确认后，在工作线程调用 `PackMigration::undo(outcome.undo, cancel)`，成功返回保管路径。令牌只在内存中，关闭对话框后仍可选择原实例。服务不写账号、不选中实例、不运行游戏。

`Accepted` 覆盖已创建和已撤销两种结果。`publishedInstance()` 只在仍存在新实例时返回名称。撤销后也应刷新托管版本和共享资源库索引。对话框通过 `taskAdded` 向现有下载中心转发任务。预览和撤销时的取消均等待当前阶段退出。创建与撤销确认框默认选择“取消”。

## CurseForge 来源

文件选择框支持 Modrinth 的 `.mrpack` 或 ZIP，以及 CurseForge 的 ZIP 或 `manifest.json`。CurseForge 文件在用户确认后联网核验，再传入已解析的包，迁移模块不读取密钥、不猜测发布、不从本地文件名反推项目。

1. 来源侧在用户选定 ZIP 或 `manifest.json` 并确认分发下载后，用 `PackImport::open`、`prepare(library, includeOptional)`、现有下载器和 `linkFiles(library)` 完成目标包的解析、选择和下载。每一步都要检查结果，不能跳过 `prepare` 后用空清单继续。
2. 在后台调用 [ModUpdate::verifiedCurseForgeReleases](../../include/ModUpdate/CurseForgeUpdates.hpp)`(*job->pack, cancel)`。返回错误时停止。成功后构造 `PackMigration::ResolvedPack{job->pack, std::move(*pins)}`，不再变动 `pack` 的清单、目录及文件。
3. 在界面线程对同一对话框调用 `dialog->setResolvedPack(std::move(resolved))` 再 `open()`，或在后台直接调用 `planResolved(request, std::move(resolved), cancel)`。迁移重新核对项目与文件 ID、游戏和加载器、单个授权 HTTPS 直链、大小、SHA-1、必需与排斥关系，补录普通覆盖文件的 SHA-512。不会把临时直链或本机路径写入 `zml/modpack.json`。来源层负责在线核验，迁移只接收已就绪的文件。

## 文件策略、失败和回退

- 已关联的原包要求同来源、同名称。若有双方项目 ID，须一致。Modrinth 还要求有效原包 SHA-512 和匹配的依赖记录。同名只作本地保护，不能证明同一发布者。没有原包记录时允许明确选择目标包并保留现存配置，无法推断用户以前删除过哪些默认配置。
- 预览按路径和摘要列出新增、移除、更替、保留与跳过。默认配置未变化时跟随目标包。识别到本地修改、用户新增或主动删除时保留本地决定。范围为 `options.txt`、`optionsof.txt`、`optionsshaders.txt` 及 `config/`、`defaultconfigs/`、`kubejs/config/` 中 `Plan.cpp::settings` 列出的配置扩展名。其他包外文件与旧脚本只留在原实例。目标脚本可能在游戏运行时执行。
- 独立复制截图、用户选择的 `saves/` 和 `zml/disabled-resources/saves/`，不使用包内的存档、截图或服务器列表。可变数据不做硬链接。复用生命周期模块的路径与隐私过滤，不复制其识别出的敏感配置、会话锁、账号选择、Java 路径、JVM 参数、云绑定和旧实例的客户端补丁。不保证能识别任意第三方自定义格式内的隐私信息。
- 只接受锁定的 Minecraft 原版或单个 Fabric、Quilt、Forge、NeoForge。按启动器扫描顺序复用精确匹配且文件校验通过的托管版本。已匹配但损坏的版本提示先修复，未匹配时才按需安装。多加载器、浮动版本、已知加载器冲突、重复 ID 和可判断的必需或排斥版本冲突均不可强制继续。外部 JAR 在下载后、发布前复核。未知依赖、内嵌 JAR 和复杂范围只报告不确定性，不做联合求解。
- 预览和发布阶段使用 `InstanceModLock`。下载安装期间原实例若有变化，发布前复核失败即停止。整合包下载和应用在根下私有 `.zml-migrate-XXXXXX/instances/staged` 内使用既有更新事务。正式目录在同一暂存区的 `next` 中重建，写入 `zml/config.json`、`zml/modpack.json` 及模组索引。不会带上隔离事务的撤销历史。已校验的共享资源可以硬链接到 `.modlib`。
- 发布使用 `zml/.instance-create.lock`、`zml/install.lock` 和生命周期锁，在原实例创建 `SnapshotSource::Update` 的配置修订版。配置修订版不含存档。最终复核源内容、目标文件和链接、名称、启动选择、托管环境，再同卷一次性无覆盖移动到 `instances/<新名称>`。取消或错误会丢弃暂存区，已提交的托管版本、共享缓存或已写好的配置修订版可以保留。发布完成后才到达的取消请求按成功处理。
- 撤销只接受目录身份和文件清单均未变化、未被选中、未加入分组且未被占用的新实例。移至 `<根>/zml/pack-migrations/<UUID>/instances/<名称>`，不永久删除任何用户文件。[存储审计](02-storage-management.md)会保留撤销副本的引用。变更过的副本请保留并手动选择原实例。
- 预览和提交会在后台多次读取实例内容。沿用生命周期的总量限制（32 GiB、20 万条）和目标包 5 万文件上限，大实例可能耗时。取消会等待正在进行的解压、单次扫描或快照结束。此操作不保证世界升级、降级、Java、模组和配置的实际运行兼容性，启动前需单独备份重要存档。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/packmigration -B build/packmigration-tests
cmake --build build/packmigration-tests -j2
ctest --test-dir build/packmigration-tests --output-on-failure
```

测试覆盖版本和加载器变化、文件差异、存档复制、取消、撤销和跨来源校验。
