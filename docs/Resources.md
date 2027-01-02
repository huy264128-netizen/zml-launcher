# 资源下载与实例资源管理

## 搜索整合包

1. 打开「资源下载」，在左侧的资源类型下拉框中选择「整合包」，再选择 Modrinth 或 [CurseForge](#curseforge-设置)。没有实例也能搜索。
2. 输入关键词，点击「搜索」。游戏版本和加载器默认不限，也可填写 Minecraft 版本、选择 Fabric、Forge、NeoForge 或 Quilt。选择项目后，可按发布渠道筛选版本并查看文件详情。
3. 在首页选好游戏目录，回到搜索结果，选择可信的客户端文件并点击「下载并导入整合包…」。Modrinth 使用 `.mrpack`，CurseForge 使用 ZIP。若来源不允许分发或未提供可校验的客户端文件，可点击「项目主页」查看作者说明。
4. 启动器会切回首页，下载并校验整合包。核对游戏目录、版本和新实例名称，确认后才会安装到新实例。取消导入会清理临时文件。已有本地整合包可直接使用首页的「导入整合包」。

## 安装到指定实例

1. 在「资源管理」中双击已有实例，打开「资源包」「光影包」「数据包」或「地图」。安装数据包时还要明确选中一个已有存档。
2. 点击「下载资源」会带着实例、资源类型和目标存档打开「资源下载」。也可以直接在顶部打开该页，再检查目标实例和安装路径。
3. 选择来源，输入检索词并点击「搜索」。选择项目、兼容的发布版本和 ZIP 文件，查看来源、版本、直链及摘要。点击「安装到所选实例」。安装地图时还要确认新存档的名称。
4. 在顶部「下载中心」查看下载进度。安装完成后回到「资源管理」对应的资源标签。共享资源库命中时不会出现新下载任务。

| 类型 | 在线来源 | 目标路径和使用方式 |
| --- | --- | --- |
| 模组 | Modrinth、CurseForge | `mods/`。按 Minecraft 和 Fabric、Quilt、Forge 或 NeoForge 筛选，解析[模组依赖](ModSource.md)。本地 JAR 和开关在[模组管理](InstalledMods.md)。 |
| 资源包 | Modrinth、CurseForge | `resourcepacks/`。在游戏的资源包设置里选择。 |
| 光影包 | Modrinth、CurseForge | `shaderpacks/`。先在游戏中配置兼容的光影加载器，再选择光影包。 |
| 数据包 | Modrinth、CurseForge | `saves/<存档名>/datapacks/`。只写入选定存档。首次加载前建议[备份存档](InstanceLifecycle.md)。 |
| 地图 | CurseForge | 解压到新目录 `saves/<存档名>/`。在单人游戏列表中打开。 |

### 资源卡片

每张卡片显示资源名称、类型和存储方式。ZIP 还会显示文件大小，数据包会显示目标存档。可以按文件名搜索，按名称、状态或存储方式排序。点击卡片右侧开关或选中后按空格切换状态。选中资源后可打开所在目录，按 Delete 移除时仍需确认。「仅缓存」的地图没有启停开关。

图标按需在后台读取，不联网，也不把图标解压到实例目录。资源包、数据包和光影包优先读取 ZIP 或文件夹根目录的 `pack.png`，其次尝试 `icon.png`。光影包还会查找 `logo.png` 和 `shaders/` 中的同名图标。地图优先读取存档目录的 `icon.png`，缺失时查找安装包内与 `level.dat` 同级的图标。没有可用图标时显示对应资源类型的图标。外部替换图标后按 F5 刷新。

### 本地 ZIP 和开关

在「资源管理」对应的资源标签中点击「导入 ZIP…」可选择自己有权使用的文件，无需联网或 API Key。只导入可信内容。资源包和数据包的 ZIP 根目录应包含有效的 `pack.mcmeta`，并分别带有 `assets/` 或 `data/` 下的文件。光影包根目录应有 `shaders/` 下的文件。地图应包含唯一的非空 `level.dat`，可以放在顶层或内部目录，安装时只取该存档目录。

「启用」表示文件位于游戏可读取的位置。资源包、光影包的游戏内选项仍由玩家决定。请先退出游戏再更改资源。禁用资源包、光影包或地图时会移到实例的 `zml/disabled-resources/`。禁用的数据包保存在该存档的 `zml/disabled-datapacks/`，会随存档一起移动。启用时移回原位置，不覆盖同名项。可点击「刷新」重新扫描外部修改。

在「地图」中选中已启用或已禁用的存档，点击「备份」，会在 `zml/disabled-resources/saves/` 创建独立副本。文件夹名按本地时间生成，例如 `家_2026-12-26_15-30-00`，重名时追加 `-2`、`-3` 等。原存档及其启用状态保持不变。副本默认禁用，打开副本的开关即可在游戏中使用，游戏内的世界名称沿用原名。备份不复制安装包缓存，「仅缓存」条目无法备份。

同一个游戏根目录下的实例通过 `.modlib/` 和硬链接共享已校验的 ZIP。不要直接修改共享 ZIP，请卸载后重新导入。卸载只移除当前实例的 ZIP 链接，最后一处引用消失后回收库文件。对自行放入的普通本地 ZIP，卸载会删除这个文件，需要先确认。已有资源文件夹可切换启用状态，不提供递归删除。

地图的原始 ZIP 缓存在 `zml/map-archives/<存档名>/`。解压出的文件独立可写。点击「移除安装包缓存」保留存档和游戏进度。在启动器外移动或删除存档后，原名可能仍显示为「仅缓存」。移除该行的缓存即可重新使用原名，不会删除改名或迁移后的存档。

## CurseForge 设置

打开「设置 → 镜像源 → CurseForge」，使用官方查询时输入已获授权的 API Key。也可在资源下载页选中 CurseForge 后点「镜像源」直达。启用 MCIM 后可免密钥查询，详见[镜像源](LauncherSettings.md#镜像源)。有关申请和使用条件请查看 [CurseForge 官方 REST API 说明](https://docs.curseforge.com/rest-api/)。请勿使用其他应用的密钥。密钥仅存于当前进程，可手动清除，退出后需要重新输入。输入时不校验，搜索或导入时才向 `api.curseforge.com` 发送请求。不会把密钥传给 CDN、Modrinth、下载器或游戏。详见[隐私说明](Privacy.md)。

在线检索通过启用的 API 获取项目和文件，安装前核对项目归属、可用性、分发许可和文件信息。若作者[关闭第三方分发](https://support.curseforge.com/support/solutions/articles/9000207877-project-distribution-toggle)、项目已下架、缺少官方可用直链或 SHA-1，ZML 不会推算下载地址、切换到镜像或借本地缓存绕过限制。请查看官方项目说明。遇到授权错误请检查密钥权限，请求过于频繁时稍后再试。

## 导入 CurseForge 整合包

在「首页 → 导入整合包」选择可信的 [CurseForge 导出 ZIP](https://support.curseforge.com/support/solutions/articles/9000197908)，或单独的 `manifest.json`。确认新实例名称，可选文件默认不导入。清单有待解析文件且没有可用查询源时，会提示打开设置。

- 支持 ZIP 根目录的 `manifest.json`，清单格式为 `minecraftModpack` 版本 1。使用清单指定的覆盖目录，默认 `overrides/`。单独的 JSON 只导入清单文件，不会扫描相邻目录。Modrinth 包的导入和更新见[实例管理](InstanceManagement.md#导入-modrinth-整合包)。
- 可选原版或单个 Forge、NeoForge、Fabric、Quilt 加载器。使用清单固定的项目 ID 和文件 ID，按批次查询已启用的接口。支持清单列出的模组 JAR、资源包和光影包 ZIP。需要指定目标存档的独立资源请从首页的「数据包」标签导入。
- 在下载前核实所有选定文件。遇到未授权、缺失、编号不匹配、文件冲突或不支持的类别时会报告错误，保留原实例。下载完成后检查大小和 SHA-1。模组来源记录在新实例的 `zml/mods.json`，不参与 Modrinth 整合包更新。
- ZIP 条目上限 5 万，压缩包及解压总量各不超过 4 GiB，清单不超过 16 MiB，最多 5000 条文件记录。拒绝链接、重复或越界路径，以及试图写入实例 `zml/` 的覆盖文件。安装不会自动启动游戏。

## 开发验证

以下测试使用本机回环服务、临时实例和模拟下载器，无需外部账号或真实密钥。生产构建不开放 CurseForge 测试端口。

```sh
cmake -S tests/resources -B build/resource-tests
cmake --build build/resource-tests -j2
ctest --test-dir build/resource-tests --output-on-failure

cmake -S tests/offline -B build/resource-ui
cmake --build build/resource-ui -j2 --target offline_test
ctest --test-dir build/resource-ui --output-on-failure -R 'offline_(modpackSearch|resourceStorage|resourcePage|resourceCards|curseModPage|quiltInstall|cursePackImport)$'
```

测试覆盖来源分类、分页、权限、依赖、固定文件、校验失败、跨实例去重、存档隔离和 Qt 界面按钮。Quilt 公开发行文件的独立验证见[版本安装](GameInstaller.md)。模拟测试无法验证生产 API 授权、真实整合包运行或各游戏版本的资源格式兼容性。
