# 实例管理

主窗口的“实例管理”标签左侧显示 `.minecraft` 目录下拉框和实例树。下拉框旁的“新建目录”允许输入路径，默认值为启动器可执行文件所在目录的 `.minecraft`；创建后保存到游戏目录列表。已有目录也可通过该入口加入列表。树中的分组、右键菜单、拖动和双击选择复用 `InstanceTreeWidget`。

右侧「基本设置」提供 Minecraft 和加载器版本选择。双击已有实例后可切换到[模组管理](InstalledMods.md)，导入、启用、禁用或卸载该实例的模组。修改 Minecraft 版本会清空加载器选择，再按新版本列出候选。选择一种加载器会清空其他加载器。切换实例或版本后，需要重新选择可信的本地 OptiFine 包。版本清单首次显示时获取，也可手动刷新。已安装版本会进入候选列表。

点击“新建实例”进入相同表单，此时名称可编辑并显示“作为版本”复选框：

- 默认保存在 `<游戏根>/instances/<名称>`，实例自己的存档和设置位于此目录。
- 勾选后保存在 `<游戏根>/versions/<名称>`，作为可直接选择的普通版本入口。

双击已有独立实例后可编辑其 Minecraft/加载器选择；名称和存储类型保持不变。保存不会移动或删除存档、模组以及其他实例配置。切换 Minecraft/加载器后，已有模组是否兼容仍须用户处理。

已有的“作为版本”实例只展示 Minecraft/加载器信息，下拉框禁用且不提供保存按钮；底层存储接口同样拒绝修改此类条目的版本要求。这类实例用于容纳对版本 JAR 有侵入式修改的安装，不能通过切换托管依赖重写其 JSON 或 JAR。新建时仍可选择 Minecraft/加载器并勾选“作为版本”。

创建或保存时先查找匹配的托管依赖，否则安装 `[Managed]<Minecraft>[-<加载器名>-<加载器版本>]`。支持原版和 Forge、NeoForge、Fabric、LiteLoader、Rift、CleanroomLoader 或 OptiFine。OptiFine 需由用户提供可信的安装 JAR，安装时会运行包内补丁程序。其他来源和历史版本限制见[版本安装](GameInstaller.md)。安装任务使用共享 `DownloadManager`，显示于首页下载列表。Java 处理器沿用 `GameInstaller` 的运行时选择规则。

安装成功后通过 `DotMinecraft::storeInstance()` 校验并保存。独立实例把版本要求写入自身 `zml/config.json`；普通版本入口的 JSON 继承上述托管版本，`zml/version.json` 保存版本元数据且 `managed=false`。托管依赖不会作为普通实例出现在树中。名称不能与现有实例、版本目录或逻辑集合冲突，禁止路径分隔符及保留的 `[Managed]` 前缀。

`AppContext::initializeInstances()` 同时扫描 `versions` 和 `instances`。独立实例通过自身目录保持身份，根据配置关联共享不可变版本快照；更换依赖不会改变实例名称或设置路径。保存后选中该实例并通知首页刷新对应游戏目录；游戏运行时首页保持现有运行上下文。

验证：`tests/offline` 中的 `instanceManagement` 覆盖下拉联动、目录选择、两种存储方式、编辑和重启恢复、保留配置/游戏文件、已有版本只读及重名拒收；`managementInstallation` 使用本地模拟下载验证原版、NeoForge 安装、任务展示信号和从首页启动测试 Java 主类。

## 导入 Modrinth 整合包

在实例管理页选择游戏目录，点击“导入整合包”，打开可信的 `.mrpack` 或根目录含 `modrinth.index.json` 的 ZIP，确认新实例名称。支持 [Modrinth v1](https://support.modrinth.com/en/articles/8802351-modrinth-modpack-format-mrpack) 的原版、Forge、NeoForge 和 Fabric 客户端包。暂不支持 Quilt、CurseForge 清单和普通游戏目录备份。

导入包含客户端可选文件，跳过服务端专用文件。相同路径优先使用 `client-overrides/`，其次为 `overrides/`，最后为清单下载。下载选择首个受支持的 HTTPS 地址（cdn.modrinth.com、github.com、raw.githubusercontent.com 或 gitlab.com），通过 DownloadManager 校验文件大小和 SHA-1。进度可在首页下载列表查看。

解压限制为 5 万个归档条目、16 MiB 清单和 4 GiB 解压内容。拒绝链接、越界写入及覆盖实例的 `zml/` 配置。所有文件在游戏根目录临时暂存，托管版本就绪后连同配置一起移入 `instances/<名称>`，随后选中新实例。重名时不会覆盖。导入不会自动启动游戏。
