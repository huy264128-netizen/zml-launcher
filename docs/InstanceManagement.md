# 实例管理

主窗口的“实例管理”标签左侧显示 `.minecraft` 目录下拉框和实例树。下拉框旁的“新建目录”允许输入路径，默认值为启动器可执行文件所在目录的 `.minecraft`；创建后保存到游戏目录列表。已有目录也可通过该入口加入列表。树中的分组、右键菜单、拖动和双击选择复用 `InstanceTreeWidget`。

右侧使用网格布局显示 Minecraft 和各加载器的版本下拉框。修改 Minecraft 版本会清空加载器选择，并根据新版本重新填充可用列表。Forge、NeoForge、Fabric、Rift、CleanroomLoader 互斥；OptiFine、LiteLoader 只保留原版/Forge 组合。版本清单首次显示时获取，可手动刷新；已安装版本也会进入候选列表。

点击“新建实例”进入相同表单，此时名称可编辑并显示“作为版本”复选框：

- 默认保存在 `<游戏根>/instances/<名称>`，实例自己的存档和设置位于此目录。
- 勾选后保存在 `<游戏根>/versions/<名称>`，作为可直接选择的普通版本入口。

双击已有独立实例后可编辑其 Minecraft/加载器选择；名称和存储类型保持不变。保存不会移动或删除存档、模组以及其他实例配置。切换 Minecraft/加载器后，已有模组是否兼容仍须用户处理。

已有的“作为版本”实例只展示 Minecraft/加载器信息，下拉框禁用且不提供保存按钮；底层存储接口同样拒绝修改此类条目的版本要求。这类实例用于容纳对版本 JAR 有侵入式修改的安装，不能通过切换托管依赖重写其 JSON 或 JAR。新建时仍可选择 Minecraft/加载器并勾选“作为版本”。

创建/保存时先查找匹配的托管依赖，否则安装 `[Managed]<Minecraft>[-Forge-<加载器版本>|-NeoForge-<加载器版本>]`。目前支持原版、Forge、NeoForge 的安装；其余加载器可以查看清单和选择，缺少已安装的匹配托管依赖时会明确提示安装尚未实现。安装任务使用共享 `DownloadManager`，显示于首页下载列表。Java 处理器沿用 `GameInstaller` 的 JVM 选择规则。

安装成功后通过 `DotMinecraft::storeInstance()` 校验并保存。独立实例把版本要求写入自身 `zml/config.json`；普通版本入口的 JSON 继承上述托管版本，`zml/version.json` 保存版本元数据且 `managed=false`。托管依赖不会作为普通实例出现在树中。名称不能与现有实例、版本目录或逻辑集合冲突，禁止路径分隔符及保留的 `[Managed]` 前缀。

`AppContext::initializeInstances()` 同时扫描 `versions` 和 `instances`。独立实例通过自身目录保持身份，根据配置关联共享不可变版本快照；更换依赖不会改变实例名称或设置路径。保存后选中该实例并通知首页刷新对应游戏目录；游戏运行时首页保持现有运行上下文。

验证：`tests/offline` 中的 `instanceManagement` 覆盖下拉联动、目录选择、两种存储方式、编辑和重启恢复、保留配置/游戏文件、已有版本只读及重名拒收；`managementInstallation` 使用本地模拟下载验证原版、NeoForge 安装、任务展示信号和从首页启动测试 Java 主类。
