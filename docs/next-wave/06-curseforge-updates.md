# CurseForge 模组与整合包更新

在资源管理中打开“模组管理 → 检查更新”，选择 CurseForge 来源和更新范围。更新整合包时选择可信的导出 ZIP 或 `manifest.json`。首次关联需要当前版本的原始清单。确认前请核对文件和依赖变化，并备份重要存档。

## 约束和默认行为

- 来源由用户选择和安装记录共同确定。只有启用且记录了 `sourceId=curseforge`、项目 ID 和文件 ID 的模组会被列为独立升级候选。清单固定项、其他来源、无来源及禁用文件保留。不会上传本地摘要、猜测文件地址或用同名项目补全记录。
- 授权统一经已有的 `CurseForgeSource` 和 `getModInfo` / `pinnedFiles`。分发设置及 API 字段参考 [CurseForge 官方 API](https://docs.curseforge.com/rest-api/) 和 [作者分发设置](https://support.curseforge.com/support/solutions/articles/9000207877-project-distribution-toggle)。只接受客户端可用、带官方 HTTPS 直链的单文件，逐项核对分类、项目、发布、正大小、SHA-1、Minecraft 标签及模组加载器。受限、缺失直链、错误来源或冲突均停止对应计划。依赖和保留项目也要核对。下载器只收到可分发的直链，不接收密钥。
- 模组候选按严格晚于已装文件的发布时间、渠道、游戏版本及加载器筛选。Stable、Beta、Alpha 渠道逐级包含更稳定的版本。自动选版在重新查询后仍与检查结果一致的候选中搜索，精确发布和未选项目保持固定。与 Modrinth 共用清单约束求解器，不凭文件名认领未知模组。按来源返回的大小与 SHA-1 比对本机副本，复用或检测冲突时才在本地使用 SHA-512。
- 关联和更新都需要用户明确选择可信的 CurseForge 导出 ZIP 或 `manifest.json`。旧导入没有整合包自身的可靠项目和文件 ID，同名和共同项目只能用作防误选检查。没有按名称搜索、档案摘要反查或自动推断版本先后的逻辑。请确认预览里原版、目标版、项目和文件 ID 变化，用户选择较旧的包也会显示其实际差异。
- 首次关联只建立包记录及撤销回执。逐个核对原清单的固定文件、实际字节和 JAR 的已记录来源。旧版只在 `mods.json` 记 JAR，默认 `OptionalFiles::KeepInstalled` 只能识别这些可选模组。旧包若已包含可选资源包或光影，显式选 `IncludeAll` 并重新预览。缺少已选文件会阻断关联。关联后按上次清单保留可选项，不擅自新增。
- 原位更新适用于独立实例，要求同名、相同的运行环境、非空的固定项目集合及至少一个共同项目。Minecraft、加载器或加载器版本发生变化时，请使用[跨版本迁移](07-pack-migration.md)。按新包精确版本核对必需和互斥关系，不自动用最新版本填补漏列的前置。保留的包外 CurseForge 模组也参与核对。对包外未知 JAR 仅查询发布明确声明的不兼容项目，在本机比对。
- 支持固定的模组 JAR、资源包和光影 ZIP。对覆盖文件仅在公共 `packPath` 范围内更新仍与旧摘要一致的文件。用户已改动或删除的配置保留，新增目标被本地文件占用时停止。拒绝从覆盖目录直接带入 JAR、资源包或光影。跳过存档、服务器、截图等范围外内容。仅 JSON 输入不会删除原有覆盖文件。
- `zml/modpack.json` 保存 `schema=1`、`source=curseforge`、`name`、`version`、`dependencies`、`archiveSha512`、`files`。`dependencies` 使用 `minecraft` 和相应的 `fabric-loader`、`quilt-loader`、`forge`、`neoforge`。`files` 以实例内相对路径为键，固定条目保存字符串 `projectId`、`releaseId`、数值 `size` 和 `sha1`，覆盖文件保存 `size` 和 `sha512`。接受迁移后写入的无归档摘要记录。实际库键和模组来源由 `zml/mods.json` 维护。新记录不保存密钥、签名链接或本机归档绝对路径。
- 整合包预览不下载清单内资源。单独更新模组时可分段读取并缓存 JAR 的顶层清单。确认后先复核目录、索引和清单，再每批至多 50 条核对授权、发布及依赖，只刷新 API 返回的临时地址。然后进入同一个 `Transaction`，可复用经过验证的库文件，核验下载字节、JAR 元数据和重复 Mod ID，原子提交文件、索引和回执。失败时沿用原有回滚机制。授权状态只能验证到最后一次 API 查询。离线撤销仅覆盖最近一次成功事务，文件被外部改动后拒绝覆盖。

## 来源查询与跨版本迁移

通用查询用 `ModUpdate::sourceFor(sourceId, cancelled)`，返回 `Result<Source>`，只认 `modrinth` 和 `curseforge`。失败时报告 `error()`，不自动切换来源。`source->lookup({ref, filter, cursor})` 接收既有 `ModInfoQuery`。按已记录的项目和发布 ID 核对原件时使用空筛选、空游标。查询目标列表时发布 ID 留空，传入目标 Minecraft 与加载器并跟随 `nextCursor`。CurseForge 的 `Source::archive` 为空。

整合包迁移时，先用 `PackImport::open(path, root)` 解析，保留整个 `PackImport` 对象。用户同意获取文件后才在后台执行 `prepare(library, includeOptional)`。这一步可能命中并链接共享资源库。有待获取文件时在管理器线程调用 `GameInstaller::downloadModpack(minecraft, opened.pack)`，等待 `installationFinished`，失败或取消则停止。随后在后台执行 `opened.linkFiles(library)`，任一步失败均返回其原始错误。再在工作线程复核目标包的实际内容和分发许可。

```cpp
PackMigration::Result<PackMigration::ResolvedPack>
resolveForMigration(std::shared_ptr<const Modpack> pack, ModUpdate::Cancellation flag) {
    if (!pack)
        return std::unexpected(QStringLiteral("缺少已解析的整合包。"));
    auto pinned = ModUpdate::verifiedCurseForgeReleases(*pack, flag);
    if (!pinned)
        return std::unexpected(pinned.error());
    return PackMigration::ResolvedPack{std::move(pack), std::move(*pinned)};
}
```

每个外部项目返回一条 `ModInfo`，只有一个精确发布，无后续游标。按目标运行版本核对，结果含短期直链，限内存使用。界面线程将结果传给 `PackMigrationDialog::setResolvedPack`，或在工作线程传给 `PackMigration::planResolved(request, resolved, flag)`。迁移后写入的清单可用于后续同环境更新。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/curseforge-updates -B build/curseforge-updates-tests -DZML_CF_TEST_MIGRATION=ON
cmake --build build/curseforge-updates-tests -j2
ctest --test-dir build/curseforge-updates-tests --output-on-failure
```

测试使用本地模拟服务和临时实例，覆盖分发限制、发布核验、依赖冲突、迁移后更新和离线撤销。真实服务仍需使用获授权的 API Key 验证。
