# ZML 术语表

## 启动游戏

| 中文界面 | English | 含义 |
| --- | --- | --- |
| 标准启动 | Standard | 通常由启动器调用 Java 可执行程序运行游戏。 |
| [ZML Host](JniGameRunner.md)（宿主启动） | ZML Host | ZML 为每次运行创建独立的宿主进程。在 JVM 模式下，宿主通过 JNI 加载所选 JVM，可查看 Java 堆内存和垃圾回收情况。 |
| [使用 GraalVM 启动（实验性）](NativeImage.md) | Launch with GraalVM (experimental) | 使用 GraalVM Native Image 采集并编译游戏。标准启动使用原生可执行文件，ZML Host 加载原生共享库。 |

运行方式按游戏目录保存，GraalVM 开关按实例保存。排查 Java 内存问题时，请选择「ZML Host」并关闭 GraalVM。线程快照需要 JVM 支持 JVMTI。

## 管理实例

例如，「生存」和「模组测试」可以是两个独立实例。它们各有存档和设置，使用相同的 Minecraft 和加载器版本时，可以复用同一个托管版本。

| 中文名称 | English | 含义 |
| --- | --- | --- |
| [独立实例](InstanceManagement.md) | Independent Instance | 默认创建在 `instances/<名称>`。可在「基本设置」更换 Minecraft 版本和加载器。 |
| [版本绑定实例](InstanceManagement.md) | Version-bound Instance | 运行目录为 `versions/<名称>`。创建后，ZML 保留该版本的 JSON 和 JAR，界面中不能更换 Minecraft 版本或加载器。 |
| [托管版本](Version.md) | Managed Version | 由启动器自行管理、按需安装和复用的游戏版本。它为实例提供依赖，不在实例树中单独列出。托管身份由元数据决定，目录名前缀 `[Managed]` 只用于自动命名。 |
| [分组](InstanceNodes.md) | Group | 首页「所有实例」下的分类。右键新建或重命名分组，拖动实例可调整归属，游戏文件仍留在原处。 |
| [共享资源库](Resources.md) | Object Store | 位于游戏目录的 `.modlib`，保存可供多个实例复用的模组和资源文件。各实例分别管理启用状态。 |

## 选择恢复范围

从首页打开[「复制、备份与存档」](InstanceLifecycle.md)。如果只想撤销一次模组更新并保留之后的游戏进度，优先查看配置时间线。

| 中文名称 | English | 使用场景 |
| --- | --- | --- |
| [配置时间线](InstanceLifecycle.md#配置时间线) | Configuration Timeline | 查看、比较和回滚同一实例的配置修订版。 |
| 配置修订版 | Configuration Revision | 记录一次游戏版本、加载器、模组、运行参数和相关配置。回滚时保留存档和截图。 |
| [实例快照](InstanceLifecycle.md#实例与世界快照) | Instance Snapshot | 同时保存实例配置、存档、截图等本地数据。恢复前请核对将被替换或移除的文件。 |
| [世界快照](InstanceLifecycle.md#本地存档) | World Snapshot | 只保存一个世界，可恢复到新文件夹并保留当前进度。 |
| [实例自动化](next-wave/05-instance-automation.md) | Instance Automation | 在「基本设置」按实例设置变更前创建修订版、定时快照或退出同步等规则。 |

本地快照和实例保存在同一游戏目录。需要防范磁盘损坏时，请将完整备份另存到其他磁盘。
