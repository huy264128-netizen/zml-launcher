# 实例管理

跨设备使用存档、模组和实例版本清单时，双击已有实例，在「基本设置」打开[「云同步」](InstanceSync.md)。先退出游戏，保存绑定并预览差异。云端清单可填入独立实例的表单，核对后仍需手动「保存并安装」。

要迁移已有实例、备份存档或回滚更新，请打开左下方的[「复制、备份与存档…」](InstanceLifecycle.md)。在「配置时间线」比较修订版或回滚模组与设置，保留当前存档。在「实例与世界快照」对照磁盘变化或恢复玩家进度。也可导入 ZML ZIP 和 Prism Launcher / MultiMC 实例目录或 ZIP。新建副本或恢复前会显示文件清单。

右键点击实例可[重命名或移入回收站](next-wave/01-instance-operations.md)。在「基本设置 → 实例自动化」可以配置[自动快照与退出同步](next-wave/05-instance-automation.md)。

首页左侧显示游戏目录下拉框、实例树和启动按钮。选择列表中的目录可直接切换，也可输入路径后点“加载目录”或通过“浏览…”选择目录。下拉框下方的“新建目录…”允许输入路径，默认值为启动器可执行文件所在目录的 `.minecraft`；创建后保存到游戏目录列表。已有目录也可通过该入口加入列表。树中的分组、右键菜单、拖动和双击选择复用 `InstanceTreeWidget`。

「基本设置」用卡片展示实例名称、Minecraft 版本和各加载器的可选版本数。选中的加载器卡片会高亮。窗口较窄时，加载器自动排成一列。滚动卡片时，操作按钮固定在顶部。

双击已有实例后，右侧「启动与运行」和「基本设置」使用同一实例。切换到[模组管理](InstalledMods.md)，导入、启用、禁用或卸载该实例的模组。与模组管理并列的[「资源包」「光影包」「数据包」「地图」](Resources.md)分别管理对应资源，数据包还需选择目标存档。修改 Minecraft 版本会清空加载器选择，再按新版本列出候选。选择一种加载器会清空其他加载器。切换实例或版本后，需要重新选择可信的本地 OptiFine 包。版本清单首次显示时获取，也可手动刷新。已安装版本会进入候选列表。

点击“新建实例”进入相同表单，此时名称可编辑并显示“版本绑定实例”复选框：

- 默认创建独立实例，保存在 `<游戏根>/instances/<名称>`，实例自己的存档和设置位于此目录。
- 勾选后保存在 `<游戏根>/versions/<名称>`，创建版本绑定实例。

双击已有独立实例后可编辑其 Minecraft/加载器选择；名称和存储类型保持不变。保存不会移动或删除存档、模组以及其他实例配置。切换 Minecraft/加载器后，已有模组是否兼容仍须用户处理。

已有的版本绑定实例只展示 Minecraft/加载器信息，下拉框禁用且不提供保存按钮；底层存储接口同样拒绝修改此类条目的版本要求。这类实例用于容纳对版本 JAR 有侵入式修改的安装，不能通过切换托管依赖重写其 JSON 或 JAR。新建时仍可选择 Minecraft/加载器并勾选“版本绑定实例”。

创建或保存时先查找匹配的托管依赖，否则默认安装到 `[Managed]<Minecraft>[-<加载器名>-<加载器版本>]`。名称已占用时自动追加 `-2`、`-3` 等，保留用户填写的实例名。支持原版和 Forge、NeoForge、Fabric、Quilt、LiteLoader、Rift、CleanroomLoader 或 OptiFine。OptiFine 需由用户提供可信的安装 JAR，安装时会运行包内补丁程序。其他来源和历史版本限制见[版本安装](GameInstaller.md)。安装任务使用共享 `DownloadManager`，显示于顶部「下载中心」。Java 处理器沿用 `GameInstaller` 的运行时选择规则。

安装成功后通过 `DotMinecraft::storeInstance()` 校验并保存。独立实例把版本要求写入自身 `zml/config.json`；版本绑定实例的 JSON 继承上述托管版本，`zml/version.json` 保存版本元数据且 `managed=false`。托管版本由启动器自行管理，可供多个实例复用，不在实例树中单独列出。名称不能与现有实例、版本目录或逻辑集合冲突，禁止路径分隔符。`[Managed]` 仅用于自动命名，普通实例和版本也可使用此前缀。

`AppContext::initializeInstances()` 同时扫描 `versions` 和 `instances`。独立实例通过自身目录保持身份，根据配置关联共享不可变版本快照；更换依赖不会改变实例名称或设置路径。保存后选中该实例并通知首页刷新对应游戏目录；游戏运行时首页保持现有运行上下文。

验证：`tests/offline` 中的 `instanceManagement` 覆盖下拉联动、目录选择、两种存储方式、编辑和重启恢复、保留配置/游戏文件、已有版本只读及重名拒收；`managementInstallation` 使用本地模拟下载验证原版、NeoForge 安装、任务展示信号和从首页启动测试 Java 主类。

## 导入 CurseForge 整合包

点击「导入整合包」，选择包含 `manifest.json` 的 CurseForge ZIP 或单独的清单，确认新名称及是否包含可选文件。在「设置 → 镜像源 → CurseForge」配置当前会话的 API Key 或启用 MCIM。文件来源、分发限制和存储方式见[导入说明](Resources.md#导入-curseforge-整合包)。

## 导入 Modrinth 整合包

在首页选择游戏目录，点击“导入整合包”，打开可信的 `.mrpack` 或根目录含 `modrinth.index.json` 的 ZIP，确认新实例名称。支持 [Modrinth v1](https://support.modrinth.com/en/articles/8802351-modrinth-modpack-format-mrpack) 的原版、Forge、NeoForge、Fabric 和 Quilt 客户端包。迁移已有游戏目录请参阅[复制、备份与存档](InstanceLifecycle.md)。

导入包含客户端可选文件，跳过服务端专用文件。相同路径优先使用 `client-overrides/`，其次为 `overrides/`，最后为清单下载。下载选择首个受支持的 HTTPS 地址（cdn.modrinth.com、github.com、raw.githubusercontent.com 或 gitlab.com），通过 DownloadManager 校验文件大小和 SHA-1。进度可在首页下载列表查看。

解压限制为 5 万个归档条目、16 MiB 清单和 4 GiB 解压内容。拒绝链接、越界写入及覆盖实例的 `zml/` 配置。所有文件在游戏根目录临时暂存，托管版本就绪后连同配置一起移入 `instances/<名称>`，随后选中新实例。重名时不会覆盖。导入不会自动启动游戏。

导入 Modrinth 包时会同时保存原始归档摘要和客户端清单。今后可以在「模组管理 → 检查更新…」[检查新版、预览差异并按实例撤销](ModUpdates.md#更新整合包)。没有记录的旧实例可用当前版本的原始归档关联。
